# Runs the repository's DAP end-to-end check against the debugger hosted by a
# staged tree's kr32 executable, using an example image built by
# examples-matrix.ps1. The breakpoint source path is release-root-relative
# (`examples/members.cpp`), so the check also proves the staged tree's source
# records resolve through the debugger.
#
#   pwsh -File scripts/release-trial/dap-probe.ps1 -Root C:\kr -Tag trial
#
# Requires: the tree was staged by stage.ps1 and examples-matrix.ps1 built
# examples/build/kr32/members.kr32. Work output goes to
# build/release-trial/dap-probe-<tag>.
param(
    [string]$Root = 'C:\kr',
    [string]$Tag = 'probe'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$root = (Resolve-Path $Root).Path
$work = Join-Path $repo "build\release-trial\dap-probe-$Tag"
if (Test-Path $work) { Remove-Item -Recurse -Force $work }

$vm = Join-Path $root 'bin\kr32.exe'
$image = Join-Path $root 'examples\build\kr32\members.kr32'
$source = Join-Path $root 'examples\members.cpp'
$check = Join-Path $repo 'debugger\tests\check_dap.cmake'
foreach ($needed in @($vm, $image, $source, $check)) {
    if (-not (Test-Path $needed)) {
        throw "dap-probe: missing $needed (run stage.ps1 and examples-matrix.ps1 first)"
    }
}
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) { throw 'dap-probe: cmake was not found on PATH' }

& $cmake "-DDEMO=$vm" -DFRONTEND=kr32 -DMODE=attach "-DIMAGE=$image" `
    "-DSOURCE=$source" "-DSOURCE_PATH=examples/members.cpp" `
    "-DSOURCE_TAIL=examples/members.cpp" "-DBREAK_TOKEN=list.push_back(20)" `
    -DFUNCTION=main -DVARIABLE=list -DEVAL_LITERAL=42 `
    "-DSOURCE_TOKEN=Doubly linked list example" -DRUN_TO_EXIT=OFF `
    "-DREPO_ROOT=$root" "-DWORK=$work" -P $check
if ($LASTEXITCODE -ne 0) { throw "dap-probe: check_dap.cmake failed for $root" }
Write-Host "dap-probe: PASS ($root)"
