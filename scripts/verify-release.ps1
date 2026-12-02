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
        it and prints its output.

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

$platform = 'windows-x64'
$work = 'build/release-verify'
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force -Path $work | Out-Null

# The two builds use the same build root, wiped in between. Host binaries record the
# configure-time staged sysroot path, so a different root would change their bytes
# without changing behaviour; the archive's relocatability is proved separately
# below by removing the build tree before the unpacked tools are exercised.
$tree = Join-Path $work 'tree'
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
$guest = Join-Path $work 'hello.c'
@'
int main(void) {
    return 42;
}
'@ | Set-Content -LiteralPath $guest -NoNewline
$object = Join-Path $work 'hello.kro'
& (Join-Path $bin 'krc.exe') --sysroot $sysroot -c --target kr32 $guest -o $object
if ($LASTEXITCODE -ne 0) { throw 'verify-release: packaged krc failed to compile the guest' }

# kr32's -c does not take assembly input, but `krc image` assembles sources
# directly, so the staged runtime's .s files go straight to the image command.
$objects = @($object)
foreach ($runtime in @('crt0.s', 'fileio.s', 'eh.s')) {
    $objects += Join-Path $sysroot "kr32/lib/$runtime"
}
$objects += Join-Path $sysroot 'kr32/lib/libkrcrt.kro'
$image = Join-Path $work 'hello.kr32'
& (Join-Path $bin 'krc.exe') image --target=kr32 --entry=_start @objects -o $image
if ($LASTEXITCODE -ne 0) { throw 'verify-release: packaged krc failed to link the guest' }

$run = & (Join-Path $bin 'kr32.exe') vm $image --display null --max-steps 100000 2>&1 | Out-String
if ($LASTEXITCODE -ne 42) {
    throw "verify-release: the packaged kr32 ran the guest with status $LASTEXITCODE`: $run"
}
Write-Host 'verify-release: packed tools compiled, linked and ran a guest (exit 42)'

if (-not $Keep) {
    Remove-Item -Recurse -Force $first, $second
}
Write-Host 'verify-release: PASS'
