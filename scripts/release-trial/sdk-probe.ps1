# Configures, builds and runs the SDK consumer probe against an installed
# prefix or a release tree's sdk/ subtree.
#
#   pwsh -File scripts/release-trial/sdk-probe.ps1 -Prefix C:\kr\sdk -Tag candidate
#
# Build output goes to build/release-trial/sdk-probe-<tag>; the probe sources
# are tracked beside this script (sdk-probe/).
param(
    [Parameter(Mandatory = $true)][string]$Prefix,
    [string]$Tag = 'probe'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$prefixFull = (Resolve-Path $Prefix).Path
$source = Join-Path $PSScriptRoot 'sdk-probe'
$work = Join-Path $repo "build\release-trial\sdk-probe-$Tag"
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
& cmake -S $source -B $work -G 'Visual Studio 18 2026' -A x64 "-DCMAKE_PREFIX_PATH=$prefixFull"
if ($LASTEXITCODE -ne 0) { throw "sdk-probe: configure failed for $prefixFull" }
& cmake --build $work --config Release
if ($LASTEXITCODE -ne 0) { throw "sdk-probe: build failed for $prefixFull" }
$exe = Join-Path $work 'Release\sdk_probe.exe'
if (-not (Test-Path $exe)) { throw "sdk-probe: executable missing at $exe" }
& $exe
if ($LASTEXITCODE -ne 0) { throw "sdk-probe: consumer exited $LASTEXITCODE for $prefixFull" }
Write-Host "sdk-probe: PASS ($prefixFull)"
