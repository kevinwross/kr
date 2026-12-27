#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Proves the release archive is reproducible and self-contained.

.DESCRIPTION
    Builds the release twice from independent build directories, compares the two
    archives and their SHA256SUMS byte for byte, then unpacks one archive and
    exercises it without the source tree or a build directory:
      * all three VMs print their surface-2 version;
      * the packaged krc compiles a C guest, the packaged krc links it into a
        kr32 image from the packaged sysroot/runtime, and the packaged kr32 runs
        it and prints its output;
      * the installed krc/krcm CMake packages configure, build and link a
        consumer from the flat archive prefix and from the release layout's
        sdk/ subtree, where share/ sits one level above the package prefix;
      * the unpacked archive's installed text assets are canonical LF: no CR
        bytes and a final LF. The install folds source text and the pack folds
        generated CMake files, so the archive does not depend on the checkout's
        EOL state.

    The verifier never edits the checkout's canonical bin/ collections: the two
    temporary release builds configure KR_BIN_COLLECT=OFF (release.ps1 -BuildDir),
    and bin/ is snapshotted before and after and must be identical; a change
    fails the run.

    Archives are build output and are never committed (Q13).

.PARAMETER Version
    Release version. Default: the root project() version.

.PARAMETER Keep
    Keep the two build directories and the unpacked archive.
#>
[CmdletBinding()]
param(
    [string]$Version = '',
    [switch]$Keep
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root

# Fingerprint of a canonical collection: every file under it (executables,
# sysroot and the .revision stamp) with its SHA-256, or an explicit absent
# marker. Used to prove the temporary builds and the verification steps leave
# the checkout's bin/ and bin/debug/ exactly as they were.
function Get-CanonicalSnapshot {
    param([string]$Root, [string]$Relative)
    $path = Join-Path $Root $Relative
    if (-not (Test-Path -LiteralPath $path)) {
        return [pscustomobject]@{
            Exists = $false; Files = 0; Fingerprint = "absent:$Relative"
        }
    }
    $entries = @(Get-ChildItem -LiteralPath $path -Recurse -File -Force |
        Sort-Object FullName | ForEach-Object {
            $rel = [System.IO.Path]::GetRelativePath($Root, $_.FullName).Replace('\', '/')
            $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName).Hash.ToLowerInvariant()
            "$rel $hash"
        })
    return [pscustomobject]@{
        Exists = $true; Files = $entries.Count
        Fingerprint = "present:$Relative`n" + ($entries -join "`n")
    }
}

# Fails when an installed text asset in the unpacked archive is not canonical LF
# (no CR bytes, and a final LF for a non-empty file). Binary assets are skipped
# by extension; the install folds source text and the pack folds generated CMake
# files, so a CR or a missing final LF here means the payload depends on the
# checkout's EOL state or the normalizers were bypassed.
function Assert-LfTextAssets {
    param([string]$Root)
    $binaryExtensions = @(
        '.a', '.bin', '.dll', '.exe', '.gif', '.ico', '.jpg', '.kro', '.lib',
        '.o', '.obj', '.otf', '.pdb', '.png', '.ppm', '.so', '.ttc', '.ttf',
        '.wav', '.woff', '.woff2', '.zip')
    $bad = @()
    $checked = 0
    foreach ($file in (Get-ChildItem -LiteralPath $Root -Recurse -File -Force)) {
        if ($binaryExtensions -contains $file.Extension.ToLowerInvariant()) { continue }
        $checked++
        $bytes = [System.IO.File]::ReadAllBytes($file.FullName)
        $rel = [System.IO.Path]::GetRelativePath($Root, $file.FullName).Replace('\', '/')
        if ([Array]::IndexOf($bytes, [byte]13) -ge 0) {
            $bad += "$rel (CR byte)"
        } elseif ($bytes.Length -gt 0 -and $bytes[$bytes.Length - 1] -ne 10) {
            $bad += "$rel (no final LF)"
        }
    }
    if ($bad.Count -gt 0) {
        $sample = ($bad | Select-Object -First 5) -join ', '
        throw "verify-release: $($bad.Count) installed text asset(s) are not canonical LF: $sample"
    }
    return $checked
}

$platform = 'windows-x64'
# Absolute paths: CMAKE_PREFIX_PATH and the consumer build directories are
# resolved by CMake, not by this shell, and a relative prefix would not resolve
# against the repository root.
$work = Join-Path $root 'build/release-verify'
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force -Path $work | Out-Null

# The two builds use the same build root, wiped in between. Host binaries record the
# configure-time staged sysroot path, so a different root would change their bytes
# without changing behaviour; the archive's relocatability is proved separately
# below by removing the build tree before the unpacked tools are exercised.
$tree = Join-Path $work 'tree'
$canonicalBefore = Get-CanonicalSnapshot -Root $root -Relative 'bin'
foreach ($pass in @('first', 'second')) {
    if (Test-Path $tree) { Remove-Item -Recurse -Force $tree }
    $out = Join-Path $work $pass
    & pwsh -NoProfile -File scripts/release.ps1 -Version $Version -Platform $platform `
        -BuildDir $tree -OutDir $out
    if ($LASTEXITCODE -ne 0) { throw "verify-release: $pass build failed" }
    if (Test-Path $tree) { Remove-Item -Recurse -Force $tree }
}
$first = Join-Path $work 'first'
$second = Join-Path $work 'second'

# The two builds are temporary (-BuildDir, KR_BIN_COLLECT=OFF); canonical bin/
# must be exactly as it was before they started.
$canonicalAfterBuilds = Get-CanonicalSnapshot -Root $root -Relative 'bin'
if ($canonicalAfterBuilds.Fingerprint -ne $canonicalBefore.Fingerprint) {
    throw ("verify-release: the temporary Release builds changed canonical bin/ " +
        "(before: $($canonicalBefore.Files) file(s), after: $($canonicalAfterBuilds.Files) file(s)); " +
        'temporary builds must configure KR_BIN_COLLECT=OFF and never collect into bin/')
}
$canonicalState = if ($canonicalBefore.Exists) {
    "unchanged ($($canonicalBefore.Files) file(s))"
} else {
    'absent before and after'
}
Write-Host "verify-release: canonical bin/ $canonicalState"

$zipName = (Get-ChildItem -Path $first -Filter '*.zip' | Select-Object -First 1).Name
$firstZip = Join-Path $first $zipName
$secondZip = Join-Path $second $zipName
$firstHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $firstZip).Hash
$secondHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $secondZip).Hash
if ($firstHash -ne $secondHash) {
    throw "verify-release: the two archives differ ($firstHash vs $secondHash)"
}
$firstSums = Get-Content (Join-Path $first 'SHA256SUMS') -Raw
$secondSums = Get-Content (Join-Path $second 'SHA256SUMS') -Raw
if ($firstSums -ne $secondSums) { throw 'verify-release: the two SHA256SUMS differ' }
Write-Host "verify-release: two builds are byte-identical ($firstHash)"

# Unpack and exercise the archive alone.
$unpack = Join-Path $work 'unpack'
New-Item -ItemType Directory -Force -Path $unpack | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem | Out-Null
[System.IO.Compression.ZipFile]::ExtractToDirectory($firstZip, $unpack)
$archiveRoot = Join-Path $unpack ([System.IO.Path]::GetFileNameWithoutExtension($zipName))
if (-not (Test-Path $archiveRoot)) { throw 'verify-release: archive has no top-level directory' }
$lfTextCount = Assert-LfTextAssets -Root $archiveRoot
Write-Host "verify-release: installed text assets are LF ($lfTextCount file(s) checked)"
$bin = Join-Path $archiveRoot 'bin'
$sysroot = Join-Path $archiveRoot 'share/krc/sysroot'

foreach ($vm in @('kr32', 'kr216', 'kr232')) {
    $output = & (Join-Path $bin "$vm.exe") --version 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0 -or $output -notmatch 'krvm surface 2') {
        throw "verify-release: $vm --version failed: $output"
    }
    Write-Host "verify-release: $vm says $($output.Trim())"
}

# The debugger is inside every shipped VM: the same headless host the automated
# rows use must open, render and exit from the unpacked archive alone.
foreach ($vm in @('kr32', 'kr216', 'kr232')) {
    $debug = & (Join-Path $bin "$vm.exe") dbg --headless --frames 1 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0 -or $debug -notmatch 'frame hash') {
        throw "verify-release: $vm dbg --headless failed: $debug"
    }
    Write-Host "verify-release: $vm hosts the debugger ($($debug.Trim()))"
}

# Compile and link a guest from the packaged tools and run it on the packaged VM.
# The guest includes a sysroot header so the --sysroot path is exercised, not
# just accepted: the build tree is removed before this point, so a missing or
# wrong packaged sysroot cannot fall back to the build-time path.
$guest = Join-Path $work 'hello.c'
@'
#include <stdint.h>
int main(void) {
    uint32_t answer = 42;
    return (int)answer;
}
'@ | Set-Content -LiteralPath $guest -NoNewline
$object = Join-Path $work 'hello.kro'
& (Join-Path $bin 'krc.exe') --sysroot $sysroot -c --target kr32 $guest -o $object
if ($LASTEXITCODE -ne 0) { throw 'verify-release: packaged krc failed to compile the guest' }

# kr32's -c does not take assembly input, but `krc image` assembles sources
# directly, so the staged runtime's .s files go straight to the image command.
# libkrcrt.kro's getchar reads the DISPLAY line editor, so display.kro and its
# trampoline travel with it, exactly as the README recipe and LinkRuntime link them.
$objects = @($object)
$objects += Join-Path $sysroot 'kr32/lib/libkrcrt.kro'
$objects += Join-Path $sysroot 'kr32/lib/display.kro'
$objects += Join-Path $sysroot 'kr32/lib/display_call.s'
foreach ($runtime in @('crt0.s', 'fileio.s', 'eh.s')) {
    $objects += Join-Path $sysroot "kr32/lib/$runtime"
}
$image = Join-Path $work 'hello.kr32'
& (Join-Path $bin 'krc.exe') image --target=kr32 --entry=_start @objects -o $image
if ($LASTEXITCODE -ne 0) { throw 'verify-release: packaged krc failed to link the guest' }

$run = & (Join-Path $bin 'kr32.exe') vm $image --display null --max-steps 100000 2>&1 | Out-String
if ($LASTEXITCODE -ne 42) {
    throw "verify-release: the packaged kr32 ran the guest with status $LASTEXITCODE`: $run"
}
Write-Host 'verify-release: packed tools compiled, linked and ran a guest (exit 42)'

# The CMake packages must resolve from the unpacked archive in both layouts: the
# archive's flat prefix, and the release tree's sdk/ subtree, where the package
# configs resolve share/ one level above sdk/. The consumer links krcm::display
# and checks the sysroot, runtime and font paths the configs publish.
$consumerSrc = Join-Path $work 'sdk-consumer'
New-Item -ItemType Directory -Force -Path $consumerSrc | Out-Null
@'
cmake_minimum_required(VERSION 3.28)
project(release_sdk_consumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(krc CONFIG REQUIRED)
find_package(krcm CONFIG REQUIRED)
foreach(target IN ITEMS krc::toolchain krc::debug krcm::display krcm::presenter krcm::vmcli)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "the installed packages do not export ${target}")
    endif()
endforeach()
foreach(var IN ITEMS KRC_SYSROOT KRC_KR32_RUNTIME_DIR KRC_PRESENTER_FONTS_DIR)
    if(NOT EXISTS "${${var}}")
        message(FATAL_ERROR "${var} does not exist: ${${var}}")
    endif()
endforeach()
if(NOT EXISTS "${KRC_PRESENTER_FONTS_DIR}/OFL-JetBrainsMono.txt")
    message(FATAL_ERROR "the font licence is missing under ${KRC_PRESENTER_FONTS_DIR}")
endif()
add_executable(release_sdk_consumer main.cpp)
target_link_libraries(release_sdk_consumer PRIVATE krcm::display)
'@ | Set-Content -LiteralPath (Join-Path $consumerSrc 'CMakeLists.txt') -Encoding ascii
@'
#include <krc/version.h>
#include <krcm/display/text_display.h>

int main() {
    krcm::display::TextDisplay display;
    if (display.rows() != 30 || display.cols() != 80) return 1;
    return 0;
}
'@ | Set-Content -LiteralPath (Join-Path $consumerSrc 'main.cpp') -Encoding ascii

# The release layout keeps the SDK in <root>/sdk and share/ beside it.
$sdkLayout = Join-Path $work 'sdk-layout'
if (Test-Path $sdkLayout) { Remove-Item -Recurse -Force $sdkLayout }
Copy-Item -Recurse $archiveRoot $sdkLayout
New-Item -ItemType Directory -Force -Path (Join-Path $sdkLayout 'sdk') | Out-Null
Move-Item (Join-Path $sdkLayout 'include') (Join-Path $sdkLayout 'sdk\include')
Move-Item (Join-Path $sdkLayout 'lib') (Join-Path $sdkLayout 'sdk\lib')

$layoutCases = @(
    @{ Name = 'flat prefix'; Prefix = $archiveRoot; Tag = 'flat' },
    @{ Name = 'sdk/ layout'; Prefix = (Join-Path $sdkLayout 'sdk'); Tag = 'sdk' }
)
foreach ($case in $layoutCases) {
    $sdkBuild = Join-Path $work "sdk-consumer-$($case.Tag)"
    & cmake -S $consumerSrc -B $sdkBuild -G 'Visual Studio 18 2026' -A x64 `
        "-DCMAKE_PREFIX_PATH=$($case.Prefix)"
    if ($LASTEXITCODE -ne 0) {
        throw "verify-release: the SDK consumer configure failed for the $($case.Name)"
    }
    & cmake --build $sdkBuild --config Release
    if ($LASTEXITCODE -ne 0) {
        throw "verify-release: the SDK consumer build failed for the $($case.Name)"
    }
    $sdkExe = Join-Path $sdkBuild 'Release/release_sdk_consumer.exe'
    if (-not (Test-Path $sdkExe)) {
        throw "verify-release: the SDK consumer executable is missing at $sdkExe"
    }
    $sdkRun = & $sdkExe 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) {
        throw "verify-release: the SDK consumer failed for the $($case.Name) with status $LASTEXITCODE`: $sdkRun"
    }
    Write-Host "verify-release: CMake packages resolved and linked from the $($case.Name)"
}

# The whole run, not only its builds, must leave the canonical collections alone.
$canonicalEnd = Get-CanonicalSnapshot -Root $root -Relative 'bin'
if ($canonicalEnd.Fingerprint -ne $canonicalBefore.Fingerprint) {
    throw 'verify-release: a verification step changed canonical bin/'
}

if (-not $Keep) {
    Remove-Item -Recurse -Force $first, $second
}
Write-Host 'verify-release: PASS'
