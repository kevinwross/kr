# Rebuilds the KR32 debugger fixture from source with the in-tree toolchain.
#
# The container is checked in because the adapter tests must run without a
# compiler, but it is not hand-made: this script is how it is produced.
#
# Every compile runs from the checkout root and names the source relative to it,
# because the source path is embedded in the image's debug data: an absolute or
# component-relative path makes the fixture reproducible only on the machine or
# layout that recorded it, and `CheckFixtureDrift.cmake` could not rebuild it
# elsewhere. The recorded path is relative to the checkout root, which is the
# debugger's default source root, so a fixture's source pane resolves from a
# checkout without --source-root.
#
# Set KRC/KRLD to a build's tools and KRC_SYSROOT to its staged sysroot; the
# defaults are the Windows Debug build. The runtime object comes from this tree's
# compiler sources (krc/targets/kr32/runtime).
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)))
$krc = if ($env:KRC) { $env:KRC } else { Join-Path $root 'build\windows-msvc-debug\krc\host\bin\Debug\krc.exe' }
$krld = if ($env:KRLD) { $env:KRLD } else { Join-Path $root 'build\windows-msvc-debug\krc\host\bin\Debug\krld.exe' }
$sysroot = if ($env:KRC_SYSROOT) { $env:KRC_SYSROOT } else { Join-Path $root 'build\windows-msvc-debug\krc\stage\sysroot' }
$work = Join-Path $root 'build\kr32-fixtures'
$fixture = 'debugger/tests/fixtures/kr32'

if (-not (Test-Path $krc)) { throw "krc not found at $krc; set KRC" }
if (-not (Test-Path $krld)) { throw "krld not found at $krld; set KRLD" }
if (-not (Test-Path $sysroot)) { throw "sysroot not found at $sysroot; set KRC_SYSROOT" }
New-Item -ItemType Directory -Path $work -Force | Out-Null
New-Item -ItemType Directory -Path $PSScriptRoot -Force | Out-Null

$rootDir = (Resolve-Path $root).Path
$sysrootDir = (Resolve-Path $sysroot).Path

# The whole recipe runs from the checkout root: krc records the relative source
# name, and the linker assembles crt0/getchar with their checkout-relative names.
Push-Location $rootDir
try {
    & $krc --target=kr32 --sysroot $sysrootDir -O0 -c "$fixture/m3.c" `
        -o (Join-Path $work 'm3.kro')
    if ($LASTEXITCODE -ne 0) { throw "compiling $fixture/m3.c failed" }

    & $krld (Join-Path $work 'm3.kro') 'krc/targets/kr32/runtime/crt0.s' `
        "$fixture/getchar.s" -o "$fixture/m3.kr32" `
        --base=0x10000 --entry=_start
    if ($LASTEXITCODE -ne 0) { throw 'linking m3.kr32 failed' }
} finally {
    Pop-Location
}
Write-Host 'wrote m3.kr32'
Get-FileHash (Join-Path $fixture 'm3.kr32') -Algorithm SHA256 | Format-List
