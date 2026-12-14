#!/usr/bin/env pwsh
# Thin PowerShell entry point for scripts/measure-kr232-allocator.py.
#
# The measurement, parsing and table live in the Python script; this wrapper
# only finds an interpreter and forwards the arguments unchanged.  Run it from
# any directory; the Python script resolves the repository from its own path.
#
#   pwsh -File scripts/measure-kr232-allocator.ps1
#   pwsh -File scripts/measure-kr232-allocator.ps1 --tag current --compare-to build/local-alloc-measure/baseline/summary.tsv
#
# Use '--opts=-O2,-O1' (one token) when selecting optimisation levels.

$ErrorActionPreference = 'Stop'
$script = Join-Path $PSScriptRoot 'measure-kr232-allocator.py'
if (-not (Test-Path -LiteralPath $script)) {
    [Console]::Error.WriteLine("measure-kr232-allocator: missing $script")
    exit 2
}

$interpreter = $null
foreach ($candidate in @('python', 'python3', 'py')) {
    $command = Get-Command -Name $candidate -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($null -ne $command) {
        $interpreter = $command.Source
        break
    }
}
if ($null -eq $interpreter) {
    [Console]::Error.WriteLine(
        'measure-kr232-allocator: no Python interpreter found (looked for python, python3, py on PATH)')
    exit 2
}

& $interpreter $script @args
exit $LASTEXITCODE
