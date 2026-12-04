# Rebuilds the kr232 fixtures from source with the in-tree toolchain.
#
# The containers are checked in because the adapter tests must run without a
# compiler, but they are not hand-made: this script is how they are produced.
#
# Every compile runs from the checkout root and names the source relative to it,
# because the source path is embedded in the image's debug data: an absolute or
# component-relative path made the fixture reproducible only on the machine or
# layout that recorded it, and `CheckFixtureDrift.cmake` could not rebuild it
# elsewhere. The recorded path is relative to the checkout root, which is the
# debugger's default source root, so a fixture's source pane resolves from a
# checkout without --source-root.
#
# Set KRC/KRLD to a build's tools and KRC_SYSROOT to its staged sysroot; the
# defaults are the Windows Debug build. The runtime and kernel sources come from
# this tree (`krc/` and `vm/kr232/`).
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)))
$krc = if ($env:KRC) { $env:KRC } else { Join-Path $root 'build\windows-msvc-debug\krc\host\bin\Debug\krc.exe' }
$krld = if ($env:KRLD) { $env:KRLD } else { Join-Path $root 'build\windows-msvc-debug\krc\host\bin\Debug\krld.exe' }
$sysroot = if ($env:KRC_SYSROOT) { $env:KRC_SYSROOT } else { Join-Path $root 'build\windows-msvc-debug\krc\stage\sysroot' }
$work = Join-Path $root 'build\kr232-fixtures'
$fixtures = 'debugger/tests/fixtures/kr232'

if (-not (Test-Path $krc)) { throw "krc not found at $krc; set KRC" }
if (-not (Test-Path $krld)) { throw "krld not found at $krld; set KRLD" }
if (-not (Test-Path $sysroot)) { throw "sysroot not found at $sysroot; set KRC_SYSROOT" }
New-Item -ItemType Directory -Path $work -Force | Out-Null
New-Item -ItemType Directory -Path $PSScriptRoot -Force | Out-Null

$rootDir = (Resolve-Path $root).Path
$sysrootDir = (Resolve-Path $sysroot).Path
$fixtureRoot = (Resolve-Path $PSScriptRoot).Path
$workText = (Resolve-Path $work).Path -replace '\\', '/'

# Both helpers run from the checkout root: the compiler records the relative
# source name, and the linker assembles .s inputs with their checkout-relative
# names, so the debug payload resolves against the checkout root.
function Compile-From([string] $source, [string] $output, [string[]] $extra = @()) {
    Push-Location $rootDir
    try {
        & $krc -c --target kr232 --sysroot $sysrootDir @extra $source -o $output
        if ($LASTEXITCODE -ne 0) { throw "compiling $source failed" }
    } finally {
        Pop-Location
    }
}

function Link-Fixture([string] $image, [string[]] $objects, [string[]] $extra = @()) {
    Push-Location $rootDir
    try {
        & $krld @extra --entry=_start @objects -o (Join-Path $fixtureRoot $image)
        if ($LASTEXITCODE -ne 0) { throw "$image failed" }
    } finally {
        Pop-Location
    }
    Write-Host "wrote $image"
}

# crt0 is the entry every fixture links with.
Compile-From 'krc/targets/kr232/runtime/crt0.s' "$workText/crt0.o"

# loaded.kr232: the two-instruction program the layout and memory tests use.
Compile-From 'krc/tests/fixtures/c/kr232_min.c' "$workText/min.o"
Link-Fixture 'loaded.kr232' @("$workText/crt0.o", "$workText/min.o")

# nested_frames.kr232: two frames on the stack for the unwind test.
Compile-From 'krc/tests/fixtures/c/kr232_nested_frames.c' "$workText/nested.o"
Link-Fixture 'nested_frames.kr232' @("$workText/crt0.o", "$workText/nested.o")

# session.kr232: a console byte and a committed frame for the device tests.
Compile-From 'krc/tests/fixtures/c/kr232_session.c' "$workText/session.o"
Compile-From 'krc/targets/kr232/runtime/cons.c' "$workText/cons.o"
Compile-From 'krc/targets/kr232/runtime/gfx.c' "$workText/gfx.o"
Link-Fixture 'session.kr232' @("$workText/crt0.o", "$workText/session.o",
    "$workText/cons.o", "$workText/gfx.o")

# kernel.kr232 is the kernel the adapter runs user programs under, and
# userprint.kr232 is a program that prints through it and exits 3.
Compile-From 'vm/kr232/targets/kr232/kernel/kernel.s' "$workText/kernel.o"
Link-Fixture 'kernel.kr232' @("$workText/kernel.o")

Compile-From "$fixtures/userprint.s" "$workText/userprint.o"
Link-Fixture 'userprint.kr232' @("$workText/userprint.o") @('--base=0x08000000')

# aggregate.kr232: an array of structs and a scalar global. It links against
# crt0 only; the fixture has no libc calls.
Compile-From "$fixtures/aggregate.c" "$workText/aggregate.o"
Link-Fixture 'aggregate.kr232' @("$workText/crt0.o", "$workText/aggregate.o")

# Symbol fixtures for tests/test_kr232_symbols.cpp. They live in this tree and
# are compiled from the checkout root so the recorded source path is
# `debugger/tests/fixtures/kr232/src/...`, which resolves against the checkout
# root. No libc: the fixtures use int data only, so each image is a few
# kilobytes and links crt0 alone. -O0 keeps line stepping independent of
# optimiser decisions; promoted_o1.kr232 is the deliberate -O1 case.
$symbols = "$fixtures/src"
Compile-From "$symbols/symbols_cpp.cpp" "$workText/symbols_cpp.o" @('-O0')
Compile-From "$symbols/symbols_pair_math.cpp" "$workText/symbols_pair_math.o" @('-O0', '-I', $symbols)
Compile-From "$symbols/symbols_pair_main.cpp" "$workText/symbols_pair_main.o" @('-O0', '-I', $symbols)
Compile-From "$symbols/include_heavy.cpp" "$workText/include_heavy.o" @('-O0', '-I', "$symbols/include")
Compile-From "$symbols/promoted.cpp" "$workText/promoted.o" @('-O1')
Compile-From "$symbols/symbols_asm.s" "$workText/symbols_asm.o"
Link-Fixture 'symbols_cpp.kr232' @("$workText/crt0.o", "$workText/symbols_cpp.o")
Link-Fixture 'symbols_pair.kr232' @("$workText/crt0.o", "$workText/symbols_pair_math.o", "$workText/symbols_pair_main.o")
Link-Fixture 'symbols_include.kr232' @("$workText/crt0.o", "$workText/include_heavy.o")
Link-Fixture 'promoted_o1.kr232' @("$workText/crt0.o", "$workText/promoted.o")
# The assembly fixture defines its own _start, so it links without crt0.
Link-Fixture 'symbols_asm.kr232' @("$workText/symbols_asm.o")

# display.kr232: standard output/input on the shared display terminal page. The
# fixture uses fixture-only SYS trampolines (display_io.s) instead of the full C
# runtime, so the committed image stays small; it writes a marker to the console
# page (the debug serial) so the adapter tests can prove the devices are distinct.
Compile-From 'krc/targets/kr232/runtime/crt0.s' "$workText/crt0_far.o" @('--far-calls')
Compile-From "$fixtures/display_io.s" "$workText/display_io.o" @('--far-calls')
Compile-From "$fixtures/src/display.c" "$workText/display.o" @('--far-calls')
Link-Fixture 'display.kr232' @(
    "$workText/crt0_far.o", "$workText/display_io.o", "$workText/display.o")
Write-Host 'fixtures rebuilt; the adapter tests read them by name'
