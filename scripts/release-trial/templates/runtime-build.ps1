# Rebuilds the staged runtime objects from runtime/ sources with release-relative paths.
# The trial tree keeps compiled objects in share/krc/sysroot and sources in runtime/.
param([string]$Root = '')
$ErrorActionPreference = 'Stop'
if (-not $Root) { $Root = Split-Path -Parent $PSScriptRoot }
$Root = (Resolve-Path $Root).Path
$krc = Join-Path $Root 'bin\krc.exe'
$sysroot = Join-Path $Root 'share\krc\sysroot'
if (-not (Test-Path $krc)) { throw "krc not found at $krc" }
if (-not (Test-Path $sysroot)) { throw "sysroot not found at $sysroot" }
function Krc([string[]]$Arguments) {
    & $krc @Arguments 2>&1 | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "krc $($Arguments -join ' ') failed with exit $LASTEXITCODE" }
}
function Out-Dir([string]$Path) { New-Item -ItemType Directory -Force -Path $Path | Out-Null }
# G-248: the KR32 assembly stubs are copied into the sysroot as canonical LF
# (LF line endings, final LF) so a standalone runtime rebuild from a CRLF
# checkout never reintroduces CRLF into the staged tree. stage.ps1 also folds
# the whole tree at the end; this keeps the copy path itself correct.
function Copy-TextLf([string]$From, [string]$To) {
    $latin1 = [System.Text.Encoding]::Latin1
    $text = $latin1.GetString([System.IO.File]::ReadAllBytes($From))
    $text = $text.Replace("`r`n", "`n").Replace("`r", "`n")
    if ($text.Length -gt 0 -and -not $text.EndsWith("`n")) { $text += "`n" }
    [System.IO.File]::WriteAllBytes($To, $latin1.GetBytes($text))
}
$srcRoot = $Root
$common = @(('--source-root=' + $srcRoot), ('--sysroot=' + $sysroot))

# KR32: libc and display objects; the assembly stubs stay available as sources.
$kr32lib = Join-Path $sysroot 'kr32\lib'
Out-Dir $kr32lib
Krc (@('--target=kr32','-c') + $common + @((Join-Path $Root 'runtime\kr32\libc.c'),'-o',(Join-Path $kr32lib 'libkrcrt.kro')))
Krc (@('--target=kr32','-c') + $common + @((Join-Path $Root 'runtime\kr32\display.c'),'-o',(Join-Path $kr32lib 'display.kro')))
foreach ($stub in @('crt0.s','fileio.s','eh.s','display_call.s')) {
    Copy-TextLf (Join-Path $Root "runtime\kr32\$stub") (Join-Path $kr32lib $stub)
}

# KR216: prebuilt runtime objects; the toolchain also keeps the sources in the sysroot.
$kr216pre = Join-Path $sysroot 'kr216\lib\prebuilt'
Out-Dir $kr216pre
foreach ($stub in @('crt0.s','syscalls.s','eh.s','libc.c','display.c','printf_standard.c')) {
    $stem = [IO.Path]::GetFileNameWithoutExtension($stub)
    Krc (@('--target=kr216','-c') + $common + @((Join-Path $Root "runtime\kr216\$stub"),'-o',(Join-Path $kr216pre "$stem.kro")))
}

# KR232: narrow + far packages and the full-runtime objects used by the trial examples.
$kr232lib = Join-Path $sysroot 'kr232\lib'
$kr232far = Join-Path $kr232lib 'debug-runtime\far'
$kr232pre = Join-Path $kr232lib 'debug-runtime\prebuilt'
Out-Dir $kr232far; Out-Dir $kr232pre
$kr232inc = Join-Path $sysroot 'kr232\include'
foreach ($pkg in @('cons_user.c','gfx_user.c','fb_user.c','input_user.c','syscall6.s','display.c','display_call.s')) {
    $stem = [IO.Path]::GetFileNameWithoutExtension($pkg)
    Krc (@('--target=kr232','-c') + $common + @('-I',$kr232inc,(Join-Path $Root "runtime\kr232\$pkg"),'-o',(Join-Path $kr232lib "$stem.kro")))
    Krc (@('--target=kr232','--far-calls','-c') + $common + @('-I',$kr232inc,(Join-Path $Root "runtime\kr232\$pkg"),'-o',(Join-Path $kr232far "$stem.kro")))
}
foreach ($stub in @('crt0.s','libc_full.c','fileio_full.s','eh.s')) {
    $stem = [IO.Path]::GetFileNameWithoutExtension($stub)
    Krc (@('--target=kr232','--far-calls','-c') + $common + @('-I',$kr232inc,(Join-Path $Root "runtime\kr232\$stub"),'-o',(Join-Path $kr232pre "$stem.kro")))
}
Write-Host 'runtime objects rebuilt from runtime/ sources:'
Get-ChildItem $kr32lib -Filter '*.kro' | ForEach-Object { Write-Host "  $($_.FullName)" }
Get-ChildItem $kr216pre -Filter '*.kro' | ForEach-Object { Write-Host "  $($_.FullName)" }
Get-ChildItem $kr232pre -Filter '*.kro' | ForEach-Object { Write-Host "  $($_.FullName)" }
