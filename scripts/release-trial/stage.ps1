# Stages the release-layout trial tree from a Release install prefix plus the
# repository sources.
#
#   pwsh -File scripts/release-trial/stage.ps1 -KrRoot C:\kr -Prefix <install-prefix-or-unpacked-archive>
#
# The target is replaced wholesale; an existing non-empty target needs -Force.
# Staging copies the install payload (bin, share/krc/sysroot, share/krcm,
# sdk/include, sdk/lib, docs), promotes the portable examples, stages the
# runtime sources and builds the prebuilt runtime objects, stages the kros
# sources, and builds the kernel images. Nothing is written to the repository;
# everything the stager needs is under scripts/release-trial/templates, and it
# takes the repository sources from the checkout it lives in.
param(
    [string]$KrRoot = 'C:\kr',
    [Parameter(Mandatory = $true)][string]$Prefix,
    [string]$Revision = '',
    [switch]$Force,
    [switch]$SkipRuntimeBuild,
    [switch]$SkipKrosBuild
)
$ErrorActionPreference = 'Stop'

# scripts/release-trial (and the earlier build/release-trial) sit two levels
# below the repository root, so the same expression works from either place.
$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$repo = [System.IO.Path]::GetFullPath($repo)
if (-not [System.IO.Path]::IsPathRooted($KrRoot)) { $KrRoot = Join-Path $repo $KrRoot }
$kr = [System.IO.Path]::GetFullPath($KrRoot)
if (-not [System.IO.Path]::IsPathRooted($Prefix)) { $Prefix = Join-Path $repo $Prefix }
$Prefix = [System.IO.Path]::GetFullPath($Prefix)

function Copy-Tree([string]$From, [string]$To) {
    New-Item -ItemType Directory -Force -Path $To | Out-Null
    Copy-Item -Recurse -Force (Join-Path $From '*') $To
}
function Fail([string]$Message) { throw "stage: $Message" }

# G-248: the staged tree is canonical LF like the release archive. The repo
# checkout may be CRLF (main with core.autocrlf=true), so the staged sources,
# runtime/, examples, kros/, LICENSE/VERSION and the KR32 .s stubs copied into
# the sysroot are folded here to LF + a final LF (binary assets are skipped by
# extension; generated examples/build output is not part of the staged tree).
# Returns the count folded, the text count checked, and any file left
# non-canonical (a non-zero Bad list fails the stage).
function Normalize-StagedTree {
    param([string]$Root)
    $binaryExtensions = @(
        '.a', '.bin', '.dll', '.exe', '.gif', '.ico', '.jpg', '.kro', '.kr32',
        '.kr216', '.kr232', '.lib', '.meta', '.o', '.obj', '.otf', '.pdb',
        '.png', '.ppm', '.so', '.sym', '.ttc', '.ttf', '.wav', '.woff',
        '.woff2', '.zip')
    $latin1 = [System.Text.Encoding]::Latin1
    $folded = 0
    $checked = 0
    $bad = @()
    foreach ($file in (Get-ChildItem -LiteralPath $Root -Recurse -File -Force)) {
        $rel = [System.IO.Path]::GetRelativePath($Root, $file.FullName).Replace('\', '/')
        if ($rel.StartsWith('examples/build/', [System.StringComparison]::OrdinalIgnoreCase)) { continue }
        if ($binaryExtensions -contains $file.Extension.ToLowerInvariant()) { continue }
        $checked++
        $bytes = [System.IO.File]::ReadAllBytes($file.FullName)
        $hasCr = [Array]::IndexOf($bytes, [byte]13) -ge 0
        $needsFinalLf = ($bytes.Length -gt 0 -and $bytes[$bytes.Length - 1] -ne 10)
        if (-not $hasCr -and -not $needsFinalLf) { continue }
        $text = $latin1.GetString($bytes)
        $text = $text.Replace("`r`n", "`n").Replace("`r", "`n")
        if ($text.Length -gt 0 -and -not $text.EndsWith("`n")) { $text += "`n" }
        [System.IO.File]::WriteAllBytes($file.FullName, $latin1.GetBytes($text))
        $folded++
    }
    # Verify the result: nothing non-binary outside examples/build may carry a
    # CR or lack the final LF.
    foreach ($file in (Get-ChildItem -LiteralPath $Root -Recurse -File -Force)) {
        $rel = [System.IO.Path]::GetRelativePath($Root, $file.FullName).Replace('\', '/')
        if ($rel.StartsWith('examples/build/', [System.StringComparison]::OrdinalIgnoreCase)) { continue }
        if ($binaryExtensions -contains $file.Extension.ToLowerInvariant()) { continue }
        $bytes = [System.IO.File]::ReadAllBytes($file.FullName)
        if ([Array]::IndexOf($bytes, [byte]13) -ge 0 -or
            ($bytes.Length -gt 0 -and $bytes[$bytes.Length - 1] -ne 10)) {
            $bad += $rel
        }
    }
    return [pscustomobject]@{ Folded = $folded; Checked = $checked; Bad = $bad }
}

# --- safety and preconditions -------------------------------------------------
if ($kr -eq $repo -or $repo.StartsWith($kr + [System.IO.Path]::DirectorySeparatorChar) -or
    $kr -eq [System.IO.Path]::GetPathRoot($kr).TrimEnd('\')) {
    Fail "refusing to replace '$kr': it is the repository, an ancestor of it, or a drive root"
}
if (Test-Path $kr) {
    $existing = @(Get-ChildItem -Force $kr)
    if ($existing.Count -gt 0 -and -not $Force) {
        Fail "target '$kr' exists and is not empty; back it up and pass -Force to replace it"
    }
    if ($existing.Count -gt 0 -and $Force) {
        $leaf = Split-Path $kr -Leaf
        if ($leaf -notmatch '(?i)^kr($|-)|trial|candidate|stage') {
            Fail "refusing to replace '$kr': target name does not look like a trial tree (back it up and remove it yourself)"
        }
    }
}
foreach ($needed in @('bin\krc.exe', 'bin\krld.exe', 'bin\kr32.exe', 'bin\kr216.exe',
        'bin\kr232.exe', 'share\krc\sysroot', 'share\krcm\presenter\fonts',
        'include\krc', 'lib\cmake\krc\krc-config.cmake',
        'lib\cmake\krcm\krcm-config.cmake', 'share\doc\kr')) {
    if (-not (Test-Path (Join-Path $Prefix $needed))) {
        Fail "the install prefix '$Prefix' does not carry '$needed'; stage from a complete Release install"
    }
}

if (-not $Revision) {
    $Revision = (& git -C $repo rev-parse --short HEAD 2>$null | Select-Object -First 1)
    if (-not $Revision) { $Revision = 'unknown' }
    $dirty = & git -C $repo status --porcelain 2>$null
    if ($dirty) { $Revision = "$Revision (working tree with uncommitted changes)" }
}
$version = (Get-Content (Join-Path $repo 'CMakeLists.txt') -Raw |
        Select-String -Pattern 'project\(kr VERSION ([0-9.]+)').Matches[0].Groups[1].Value
if (-not $version) { Fail 'cannot read the root project version from CMakeLists.txt' }

if (Test-Path $kr) { Remove-Item -Recurse -Force $kr }
New-Item -ItemType Directory -Force -Path $kr | Out-Null

# --- release payload: host tools, sysroot, fonts, SDK, docs -------------------
Copy-Tree (Join-Path $Prefix 'bin') (Join-Path $kr 'bin')
Copy-Tree (Join-Path $Prefix 'share\krc\sysroot') (Join-Path $kr 'share\krc\sysroot')
Copy-Tree (Join-Path $Prefix 'share\krc\targets') (Join-Path $kr 'share\krc\targets')
# Presenter font assets travel with the package under share/krcm; the trial's
# first stage omitted them because only share/krc and share/doc were copied.
Copy-Tree (Join-Path $Prefix 'share\krcm') (Join-Path $kr 'share\krcm')
Copy-Tree (Join-Path $Prefix 'include') (Join-Path $kr 'sdk\include')
Copy-Tree (Join-Path $Prefix 'lib') (Join-Path $kr 'sdk\lib')
Copy-Tree (Join-Path $Prefix 'share\doc\kr') (Join-Path $kr 'docs')
Copy-Item (Join-Path $repo 'LICENSE') (Join-Path $kr 'LICENSE') -Force
Copy-Item (Join-Path $repo 'THIRD_PARTY_NOTICES.md') (Join-Path $kr 'THIRD_PARTY_NOTICES.md') -Force
Set-Content -LiteralPath (Join-Path $kr 'VERSION') -Value $version -Encoding ascii

# --- examples ----------------------------------------------------------------
$examples = Join-Path $kr 'examples'
New-Item -ItemType Directory -Force -Path $examples, (Join-Path $examples 'pending'),
    (Join-Path $examples 'kr32'), (Join-Path $examples 'kr232') | Out-Null

# Portable set. The names are the flat destinations; hello.cpp is staged as
# hello-class.cpp so the C and C++ hello outputs do not share the "hello" stem.
$portable = [ordered]@{
    'helloworld.cpp'    = 'krc\examples\helloworld.cpp'
    'hello-class.cpp'   = 'vm\kr32\examples\hello.cpp'
    'hello.c'           = 'vm\kr32\examples\hello.c'
    'members.cpp'       = 'krc\examples\members.cpp'
    'balanced-tree.cpp' = 'vm\kr232\examples\balanced-tree.cpp'
    'sleep-print.cpp'   = 'krc\examples\sleep-print.cpp'
    'types.c'           = 'vm\kr32\examples\types.c'
    'floats.c'          = 'vm\kr32\examples\floats.c'
    'varargs.c'         = 'vm\kr32\examples\varargs.c'
    'cxx_libc.cpp'      = 'vm\kr32\examples\cxx_libc.cpp'
    'exceptions.cpp'    = 'vm\kr216\examples\exceptions.cpp'
    'binarytree.c'      = 'vm\kr32\examples\binarytree.c'
    'strings.c'         = 'vm\kr32\examples\strings.c'
    'containers.cpp'    = 'vm\kr216\examples\containers.cpp'
    'virtual.cpp'       = 'vm\kr216\examples\virtual.cpp'
    'blackjack.cpp'     = 'krc\examples\blackjack.cpp'
    'tictactoe.cpp'     = 'krc\examples\tictactoe.cpp'
    'startrek.cpp'      = 'krc\examples\startrek.cpp'
}
$pending = [ordered]@{
    'cxx_tls.cpp'   = 'vm\kr32\examples\cxx_tls.cpp'
    'matrix.cpp'    = 'vm\kr32\examples\matrix.cpp'
    'libc-test.c'   = 'vm\kr32\examples\libc-test.c'
    'fileio.c'      = 'vm\kr32\examples\fileio.c'
}
foreach ($entry in $portable.GetEnumerator()) {
    Copy-Item (Join-Path $repo $entry.Value) (Join-Path $examples $entry.Key) -Force
}
foreach ($entry in $pending.GetEnumerator()) {
    Copy-Item (Join-Path $repo $entry.Value) (Join-Path $examples "pending\$($entry.Key)") -Force
}

# Target-specific sources. Portable and pending originals are pruned from the
# target directories so a source lives in exactly one place; the by-hand build.sh
# from the old kr216 layout and CTest input fixtures (*.txt) are not staged
# (examples/README.md owns the recipes and the short startrek transcript).
# hello.cpp is staged flat as hello-class.cpp; the original name is pruned too.
$stagedNames = @($portable.Keys) + @($pending.Keys) + @('build.sh', 'hello.cpp')
foreach ($target in @('kr32', 'kr216', 'kr232')) {
    $from = Join-Path $repo "vm\$target\examples"
    if (-not (Test-Path $from)) { continue }
    foreach ($file in Get-ChildItem $from -File) {
        if ($stagedNames -contains $file.Name) { continue }
        if ($file.Extension -eq '.txt') { continue }
        Copy-Item $file.FullName (Join-Path $examples "$target\$($file.Name)") -Force
    }
}
foreach ($file in @('krc-test-compiler.c', 'KRlibcpp.cpp', 'KRlibcpp.krc.cpp', 'ttt.c')) {
    Copy-Item (Join-Path $repo "krc\examples\$file") (Join-Path $examples "kr32\$file") -Force
}
Copy-Item (Join-Path $repo 'krc\examples\startrek.kr232.c') (Join-Path $examples 'kr232\startrek.kr232.c') -Force
Copy-Item (Join-Path $repo 'krc\examples\README.md') (Join-Path $examples 'kr32\README-krc.md') -Force
Copy-Item (Join-Path $PSScriptRoot 'templates\examples-README.md') (Join-Path $examples 'README.md') -Force
Copy-Item (Join-Path $PSScriptRoot 'templates\examples-pending-README.md') (Join-Path $examples 'pending\README.md') -Force

# --- runtime sources + target guest headers ----------------------------------
$runtime = Join-Path $kr 'runtime'
New-Item -ItemType Directory -Force -Path (Join-Path $runtime 'common\runtime'),
    (Join-Path $runtime 'kr32'), (Join-Path $runtime 'kr216'), (Join-Path $runtime 'kr232') | Out-Null
Copy-Item (Join-Path $repo 'krc\targets\common\runtime\memory.inc') (Join-Path $runtime 'common\runtime\memory.inc') -Force
Copy-Tree (Join-Path $repo 'krc\targets\kr32\runtime') (Join-Path $runtime 'kr32')
Copy-Tree (Join-Path $repo 'krc\targets\kr216\runtime') (Join-Path $runtime 'kr216')
Copy-Tree (Join-Path $repo 'krc\targets\kr232\runtime') (Join-Path $runtime 'kr232')
Copy-Tree (Join-Path $repo 'vm\kr32\include\kr32') (Join-Path $runtime 'kr32\include\kr32')
Copy-Tree (Join-Path $repo 'krc\sysroot\kr232\include\kr232') (Join-Path $runtime 'kr232\include\kr232')
# The release layout changes the relative depth of common/runtime; adjust the
# staged include spelling (a canonical move would update the source).
Get-ChildItem $runtime -Recurse -Include *.c, *.h, *.inc -File | ForEach-Object {
    $text = Get-Content -LiteralPath $_.FullName -Raw
    if ($text.Contains('../../common/runtime/memory.inc')) {
        $text = $text.Replace('../../common/runtime/memory.inc', '../common/runtime/memory.inc')
        Set-Content -LiteralPath $_.FullName -Value $text -NoNewline -Encoding utf8
    }
}
Copy-Item (Join-Path $PSScriptRoot 'templates\runtime-build.ps1') (Join-Path $runtime 'build.ps1') -Force
Copy-Item (Join-Path $PSScriptRoot 'templates\runtime-README.md') (Join-Path $runtime 'README.md') -Force

# --- kros --------------------------------------------------------------------
$kros = Join-Path $kr 'kros'
New-Item -ItemType Directory -Force -Path (Join-Path $kros 'kr32\images'),
    (Join-Path $kros 'kr232\kernel'), (Join-Path $kros 'kr232\images'), (Join-Path $kros 'kr216') | Out-Null
Copy-Tree (Join-Path $repo 'vm\kr32\kr32os') (Join-Path $kros 'kr32')
if (Test-Path (Join-Path $kros 'kr32\build')) { Remove-Item -Recurse -Force (Join-Path $kros 'kr32\build') }
# The staged KR32OS build script uses the release root and the staged ABI headers.
Copy-Item (Join-Path $PSScriptRoot 'templates\kros-kr32-build.ps1') (Join-Path $kros 'kr32\build.ps1') -Force
Copy-Item (Join-Path $PSScriptRoot 'templates\kros-kr32-README-trial.md') (Join-Path $kros 'kr32\README-trial.md') -Force
Copy-Item (Join-Path $repo 'vm\kr232\targets\kr232\kernel\kernel.s') (Join-Path $kros 'kr232\kernel\kernel.s') -Force
Copy-Item (Join-Path $repo 'vm\kr232\targets\kr232\README.md') (Join-Path $kros 'kr232\README-kr232-targets.md') -Force
Copy-Item (Join-Path $PSScriptRoot 'templates\kros-README.md') (Join-Path $kros 'README.md') -Force
Copy-Item (Join-Path $PSScriptRoot 'templates\kros-kr216-README.md') (Join-Path $kros 'kr216\README.md') -Force
Copy-Item (Join-Path $PSScriptRoot 'templates\kros-kr232-README.md') (Join-Path $kros 'kr232\README.md') -Force

# --- trial README ------------------------------------------------------------
$rootReadme = (Get-Content (Join-Path $PSScriptRoot 'templates\trial-README.md') -Raw).Replace('@REVISION@', $Revision)
Set-Content -LiteralPath (Join-Path $kr 'README.md') -Value $rootReadme -NoNewline -Encoding utf8

# --- build the prebuilt runtime objects and kernel images --------------------
if (-not $SkipRuntimeBuild) {
    Write-Host 'stage: rebuilding the prebuilt runtime objects'
    & pwsh -NoProfile -File (Join-Path $runtime 'build.ps1') -Root $kr
    if ($LASTEXITCODE -ne 0) { Fail 'runtime/build.ps1 failed' }
}
if (-not $SkipKrosBuild) {
    Write-Host 'stage: building the KR32OS images'
    & pwsh -NoProfile -File (Join-Path $kros 'kr32\build.ps1') -Krc (Join-Path $kr 'bin\krc.exe') -Out (Join-Path $kros 'kr32\images')
    if ($LASTEXITCODE -ne 0) { Fail 'kros/kr32/build.ps1 failed' }
    # Keep the built images and their maps/symbols; the build also leaves its
    # intermediate objects and generated initrd assembly in the output directory.
    Get-ChildItem (Join-Path $kros 'kr32\images') -File |
        Where-Object { $_.Extension -in '.kro', '.s' } | Remove-Item -Force
    Write-Host 'stage: building the KR232 test kernel image'
    $kernelObject = Join-Path $kros 'kr232\images\kernel.o'
    Push-Location $kr
    try {
        & (Join-Path $kr 'bin\krc.exe') -c --target=kr232 --source-root=$kr kros\kr232\kernel\kernel.s -o $kernelObject
        if ($LASTEXITCODE -ne 0) { Fail 'kr232 kernel compile failed' }
        & (Join-Path $kr 'bin\krc.exe') image --target=kr232 --entry=_start --source-root=$kr $kernelObject `
            -o (Join-Path $kros 'kr232\images\kernel.kr232')
        if ($LASTEXITCODE -ne 0) { Fail 'kr232 kernel link failed' }
    } finally { Pop-Location }
    Remove-Item -Force $kernelObject -ErrorAction SilentlyContinue
}

# --- canonical LF for the staged tree (G-248) --------------------------------
$normalized = Normalize-StagedTree -Root $kr
if ($normalized.Bad.Count -gt 0) {
    Fail ("staged tree still has non-canonical text: " + (($normalized.Bad | Select-Object -First 5) -join ', '))
}
Write-Host "stage: normalized $($normalized.Folded) text file(s) to canonical LF ($($normalized.Checked) text files checked; generated examples/build excluded)"

Write-Host "stage: staged $kr from $Prefix at $Revision"
