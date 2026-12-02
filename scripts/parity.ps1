<#
.SYNOPSIS
    Compiler parity harness: prove the merged tree's krc still produces the frozen
    compiler's bytes for the surviving targets.

.DESCRIPTION
    The oracle (migration.md §7.3) is byte equality. This skeleton runs a curated
    compiler-only corpus — source fixtures, the three runnable targets, two
    optimisation levels, and the three deterministic outputs (assembly text, KRO
    object, IR dump) — and compares (exit code, output SHA-256) against goldens.

    -Record captures the goldens from a reference compiler (the frozen family
    prefix built from krcompiler 33d0f35 before the migration).
    -Verify runs the tree's build and fails on any byte or exit-code difference.

    Every case records source paths relative to the repository root and the
    compiler's own sysroot under the `sysroot` token, because the frozen compiler
    and the tree's compiler resolve different absolute sysroot directories and both
    honour ADR 0020's fail-closed recorded-path policy.

.PARAMETER Record
    Capture the goldens with -ReferenceCompiler.

.PARAMETER Verify
    Run the tree's krc and compare against the goldens.

.PARAMETER ReferenceCompiler
    The frozen reference krc. Default: the family prefix built by the pre-split gate.

.PARAMETER ReferenceSysroot
    The reference compiler's installed sysroot (what its --root-map must cover).

.PARAMETER Compiler
    The krc under test. Default: the Debug build of this tree.

.PARAMETER Sysroot
    The tree compiler's sysroot. Default: the staged sysroot beside that build.

.PARAMETER Goldens
    The golden table. Default: p0/parity/compiler-goldens.tsv.

.EXAMPLE
    pwsh -File scripts/parity.ps1 -Record
    pwsh -File scripts/parity.ps1 -Verify
#>
[CmdletBinding(DefaultParameterSetName = 'Verify')]
param(
    [Parameter(ParameterSetName = 'Record')][switch]$Record,
    [Parameter(ParameterSetName = 'Verify')][switch]$Verify,
    [string]$ReferenceCompiler = 'C:\Users\kevin\repos\build\family-prefix\bin\krc.exe',
    [string]$ReferenceSysroot = 'C:\Users\kevin\repos\krcompiler\build\windows-msvc-debug\stage\sysroot',
    [string]$Compiler = '',
    [string]$Sysroot = '',
    [string]$Goldens = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

if (-not $Verify -and -not $Record) { $Verify = $true }
if (-not $Compiler) {
    $candidates = @(
        (Join-Path $root 'build/windows-msvc-debug/krc/host/bin/Debug/krc.exe'),
        (Join-Path $root 'build/windows-msvc-release/krc/host/bin/Release/krc.exe')
    )
    $Compiler = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $Compiler) { throw 'parity: no krc under test found; build windows-msvc-debug first' }
}
if (-not $Sysroot) {
    $Sysroot = Join-Path $root 'build/windows-msvc-debug/krc/stage/sysroot'
    if (-not (Test-Path $Sysroot)) {
        $Sysroot = Join-Path $root 'build/windows-msvc-release/krc/stage/sysroot'
    }
}
if (-not $Goldens) { $Goldens = Join-Path $root 'p0/parity/compiler-goldens.tsv' }

$fixtures = 'hello.c', 'global_only.c', 'empty_translation_unit.c', 'aggregate.c',
            'struct.c', 'hello_cpp.cpp', 'aggregate_arguments.cpp', 'struct_return.cpp',
            'string_concat.c', 'printf_float_forms.c', 'string_mutation_search.cpp',
            'exceptions.cpp'
$targets = 'kr32', 'kr216', 'kr232'
$levels = '-O1', '-O2'

$work = Join-Path $root 'build/parity'
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force $work | Out-Null

$compiler = if ($Record) { $ReferenceCompiler } else { $Compiler }
$compilerSysroot = if ($Record) { $ReferenceSysroot } else { $Sysroot }
if (-not (Test-Path $compiler)) { throw "parity: compiler '$compiler' does not exist" }
if (-not (Test-Path $compilerSysroot)) { throw "parity: sysroot '$compilerSysroot' does not exist" }

function Get-CaseHash([string]$exe, [string]$sysroot, [string]$target,
                      [string]$level, [string]$kind, [string]$source, [string]$out) {
    $common = @("--target=$target", $level, "--source-root=$root",
                "--root-map=$sysroot=sysroot")
    if ($kind -eq 'ir') {
        $lines = & $exe @common --dump-ir $source 2>&1
        $code = $LASTEXITCODE
        Set-Content -LiteralPath $out -Value ($lines -join "`n") -Encoding UTF8
    } else {
        $switch = if ($kind -eq 'asm') { '-S' } else { '-c' }
        & $exe @common $switch -o $out $source 2>&1 | Out-Null
        $code = $LASTEXITCODE
    }
    $hash = if (Test-Path $out) { (Get-FileHash $out -Algorithm SHA256).Hash } else { 'missing' }
    return @{ Code = $code; Hash = $hash }
}

$rows = [System.Collections.Generic.List[string]]::new()
foreach ($fixture in $fixtures) {
    $source = Join-Path $root "krc/tests/fixtures/c/$fixture"
    if (-not (Test-Path $source)) { throw "parity: fixture '$fixture' is missing" }
    foreach ($target in $targets) {
        foreach ($level in $levels) {
            foreach ($kind in 'asm', 'object', 'ir') {
                $extension = switch ($kind) { 'asm' { 's' } 'object' { 'kro' } 'ir' { 'ir' } }
                $out = Join-Path $work "$target$level-$kind-$fixture.$extension"
                $result = Get-CaseHash -exe $compiler -sysroot $compilerSysroot `
                                       -target $target -level $level -kind $kind `
                                       -source $source -out $out
                $rows.Add(("{0}`t{1}`t{2}`t{3}`t{4}`t{5}" -f
                    $fixture, $target, $level, $kind, $result.Code, $result.Hash))
            }
        }
    }
}

if ($Record) {
    $dir = Split-Path $Goldens -Parent
    if (-not (Test-Path $dir)) { New-Item -ItemType Directory -Force $dir | Out-Null }
    Set-Content -LiteralPath $Goldens -Value $rows -Encoding UTF8
    Write-Host ("parity: recorded {0} cases from {1} -> {2}" -f $rows.Count, $compiler, $Goldens)
    exit 0
}

$expected = [System.Collections.Generic.HashSet[string]]::new()
foreach ($line in Get-Content -LiteralPath $Goldens) { [void]$expected.Add($line) }
$mismatches = @($rows | Where-Object { -not $expected.Contains($_) })
if ($mismatches.Count -gt 0) {
    Write-Host ("parity: {0} of {1} cases differ from the goldens:" -f $mismatches.Count, $rows.Count)
    $mismatches | Select-Object -First 20 | ForEach-Object { Write-Host "  $_" }
    exit 1
}
Write-Host ("parity: {0}/{0} compiler cases byte-identical to the frozen compiler" -f $rows.Count)
