<#
.SYNOPSIS
    Headless, repeatable benchmark for the debugger's startup and hot paint paths.

.DESCRIPTION
    Two measurement layers, both headless and free of wall-clock assertions:

      1. Process rows — launch the real krdbg_demo binary for a fixed scenario
         (empty shell, each VM fixture, the DISPLAY tab) and record the median
         wall time across N runs. That is the number a user feels as "startup
         to first frame".
      2. Microbench rows — compile scripts/bench/debugger_bench.cpp against the
         build tree's krdbg_ui/krdbg_core libraries and time a render loop for
         the loaded, large-source, COM-scrollback, DISPLAY-dirty and running
         scenes. Those numbers separate the per-frame paint cost from process
         startup.

    The script never asserts on time: it prints a table and optionally writes a
    TSV. A caller can diff two TSVs. Every failure to set up a row (missing
    demo, missing compiler) is reported as SKIP, not an error.

    Run it from a Developer PowerShell (so cl.exe is on PATH) with a configured
    Windows build tree, e.g.:

        pwsh scripts/bench-debugger.ps1
        pwsh scripts/bench-debugger.ps1 -BuildDir build/windows-msvc-debug -Runs 9
        pwsh scripts/bench-debugger.ps1 -SkipMicrobench -Out perf-before.tsv

.PARAMETER BuildDir
    Configured build directory. Default: build/windows-msvc-debug when present,
    else the newest build/*/ that contains the demo.

.PARAMETER Config
    Build configuration inside BuildDir. Default: Debug.

.PARAMETER Runs
    Repetitions per process row; the median is reported. Default: 7.

.PARAMETER Iterations
    Frames per microbench sample. Default: 120.

.PARAMETER Out
    Optional TSV path for the rows.

.PARAMETER SkipMicrobench
    Only run the process rows (no compiler needed).

.PARAMETER SkipProjectBuild
    Skip the native project Build All / incremental rows (needs the toolchain).
#>
#Requires -Version 7.0
[CmdletBinding()]
param(
    [string]$BuildDir = "",
    [string]$Config = "Debug",
    [int]$Runs = 7,
    [int]$Iterations = 120,
    [string]$Out = "",
    [switch]$SkipMicrobench,
    [switch]$SkipProjectBuild
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($repo)) { $repo = (Get-Location).Path }

function Get-Median([double[]]$values) {
    if ($values.Count -eq 0) { return 0.0 }
    $sorted = [double[]]($values | Sort-Object)
    $middle = [int]($sorted.Count / 2)
    if ($sorted.Count % 2 -eq 1) { return $sorted[$middle] }
    return ($sorted[$middle - 1] + $sorted[$middle]) / 2.0
}

$rows = [System.Collections.Generic.List[object]]::new()
function Add-Row([string]$name, [double]$value, [string]$unit) {
    $rows.Add([pscustomobject]@{ Name = $name; Value = $value; Unit = $unit })
    Write-Host ("{0,-28} {1,10:N2} {2}" -f $name, $value, $unit)
}

# --- locate the build tree and the demo ------------------------------------
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $candidate = Join-Path $repo "build/windows-msvc-debug"
    if (Test-Path (Join-Path $candidate "debugger/$Config/krdbg_demo.exe")) {
        $BuildDir = $candidate
    } else {
        $BuildDir = Get-ChildItem -Path (Join-Path $repo "build") -Directory -ErrorAction SilentlyContinue |
            Where-Object { Test-Path (Join-Path $_.FullName "debugger/$Config/krdbg_demo.exe") } |
            Sort-Object LastWriteTime -Descending |
            Select-Object -First 1 -ExpandProperty FullName
    }
}
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    Write-Host "bench: SKIP — no configured build tree with krdbg_demo found."
    return
}
$BuildDir = (Resolve-Path $BuildDir).Path
$demo = Join-Path $BuildDir "debugger/$Config/krdbg_demo.exe"
if (-not (Test-Path $demo)) {
    Write-Host "bench: SKIP — $demo is missing."
    return
}

$fixtures = Join-Path $repo "debugger/tests/fixtures"
# Every command is headless: one render, then exit. The numbers include process
# start, image load, debug-info parse, first frame paint and process exit.
$scenarios = @(
    @{ name = "startup_empty"; args = @("--state", "empty", "--headless") },
    @{ name = "startup_display"; args = @("--state", "display", "--headless") },
    @{ name = "load_kr32"; args = @("--kr32", (Join-Path $fixtures "kr32/m3.kr32"), "--headless", "--no-stop-at-main") },
    @{ name = "load_kr216"; args = @("--kr216", (Join-Path $fixtures "kr216/session.kr216"), "--headless", "--no-stop-at-main") },
    @{ name = "load_kr232"; args = @("--kr232", (Join-Path $fixtures "kr232/session.kr232"), "--headless", "--no-stop-at-main") }
)

Write-Host "bench: build tree $BuildDir"
Write-Host ""
Write-Host "process rows (median of $Runs launches, includes process start/exit)"
$work = Join-Path $BuildDir "bench/work"
New-Item -ItemType Directory -Force -Path $work | Out-Null
foreach ($scenario in $scenarios) {
    $samples = [System.Collections.Generic.List[double]]::new()
    $failed = $false
    for ($run = 0; $run -lt $Runs; ++$run) {
        $watch = [System.Diagnostics.Stopwatch]::StartNew()
        try {
            & $demo @($scenario.args) *> $null
        } catch {
            $failed = $true
            break
        } finally {
            $watch.Stop()
        }
        if ($LASTEXITCODE -ne 0) { $failed = $true; break }
        $samples.Add($watch.Elapsed.TotalMilliseconds)
    }
    if ($failed -or $samples.Count -eq 0) {
        Write-Host ("{0,-28} {1,>10}" -f $scenario.name, "SKIP")
        continue
    }
    # Discard the first launch: the OS file cache warms on the first run.
    $measured = if ($samples.Count -gt 1) { $samples.GetRange(1, $samples.Count - 1) } else { $samples }
    Add-Row $scenario.name (Get-Median ([double[]]$measured)) "ms"
}

# --- native project Build All / incremental -------------------------------
if (-not $SkipProjectBuild) {
    $prefix = Join-Path $repo "bin/debug"
    $toolchain = $null
    foreach ($candidate in @($prefix, (Join-Path $repo "bin"))) {
        if ((Test-Path (Join-Path $candidate "krc.exe")) -and
            (Test-Path (Join-Path $candidate "share/krc/sysroot"))) {
            $toolchain = $candidate
            break
        }
    }
    $project = Join-Path $work "bench-project"
    if ($null -eq $toolchain) {
        Write-Host ("{0,-28} {1,>10}" -f "project_build_all", "SKIP")
    } else {
        Remove-Item -Recurse -Force $project -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force -Path $project | Out-Null
        $sources = @()
        for ($unit = 0; $unit -lt 8; ++$unit) {
            $name = "unit$unit.c"
            $sources += $name
            $text = "int fn_$unit(int x) { return x * $($unit + 3) + $unit; }`n"
            Set-Content -Path (Join-Path $project $name) -Value $text -NoNewline
        }
        $main = "int fn_0(int);`nint fn_1(int);`nint fn_2(int);`nint fn_3(int);`n" +
                "int fn_4(int);`nint fn_5(int);`nint fn_6(int);`nint fn_7(int);`n" +
                "int main(void) { return fn_0(1) + fn_1(2) + fn_2(3) + fn_3(4) + " +
                "fn_4(5) + fn_5(6) + fn_6(7) + fn_7(8); }`n"
        Set-Content -Path (Join-Path $project "main.c") -Value $main -NoNewline
        $sources += "main.c"
        $sourceList = ($sources | ForEach-Object { '"' + $_ + '"' }) -join ", "
        # A single-target v2 kr232 project: the nine benchmark units alone, the
        # catalog's standard runtime (startup only) and no optional packages, so
        # the rows measure the same per-unit compile/link loop as before.
        $document = @"
{
  "format": "krproj",
  "version": 2,
  "target": "kr232",
  "name": "bench-project",
  "build_root": ".krdbg/build",
  "sources": [$sourceList],
  "optimization": "-O2",
  "listings": false,
  "selections": {
    "runtime": "standard",
    "libraries": [],
    "kernel": null
  }
}
"@
        Set-Content -Path (Join-Path $project "bench-project.kr232proj") -Value $document

        $buildArgs = @("--project", $project, "--build", "--toolchain", $toolchain,
                       "--target", "kr232", "--headless", "--no-stop-at-main")
        # Cold build: no .krdbg/build cache exists yet.
        $watch = [System.Diagnostics.Stopwatch]::StartNew()
        & $demo @buildArgs *> $null
        $watch.Stop()
        if ($LASTEXITCODE -eq 0) {
            Add-Row "project_build_all" $watch.Elapsed.TotalMilliseconds "ms"
        } else {
            Write-Host ("{0,-28} {1,>10}" -f "project_build_all", "SKIP")
        }
        # Incremental rebuild: every object should hit the code cache. The
        # object stamps show how many units were actually recompiled (a cache hit
        # leaves the .kro untouched, a miss rewrites it), which is the measured
        # hit rate on top of the wall time.
        $objectStamps = @{}
        foreach ($object in Get-ChildItem -Path $project -Recurse -Filter *.kro -ErrorAction SilentlyContinue) {
            $objectStamps[$object.FullName] = $object.LastWriteTimeUtc.Ticks
        }
        $samples = [System.Collections.Generic.List[double]]::new()
        for ($run = 0; $run -lt $Runs; ++$run) {
            $watch = [System.Diagnostics.Stopwatch]::StartNew()
            & $demo @buildArgs *> $null
            $watch.Stop()
            if ($LASTEXITCODE -ne 0) { break }
            $samples.Add($watch.Elapsed.TotalMilliseconds)
        }
        if ($samples.Count -gt 0) {
            $measured = if ($samples.Count -gt 1) { $samples.GetRange(1, $samples.Count - 1) } else { $samples }
            Add-Row "project_rebuild_cached" (Get-Median ([double[]]$measured)) "ms"
            $recompiled = 0
            foreach ($object in Get-ChildItem -Path $project -Recurse -Filter *.kro -ErrorAction SilentlyContinue) {
                $stamp = $objectStamps[$object.FullName]
                if ($null -eq $stamp -or $stamp -ne $object.LastWriteTimeUtc.Ticks) {
                    ++$recompiled
                }
            }
            if ($objectStamps.Count -gt 0) {
                $hitRate = 100.0 * ($objectStamps.Count - $recompiled) / $objectStamps.Count
                Add-Row "project_cache_hit_rate" $hitRate "%"
            }
        } else {
            Write-Host ("{0,-28} {1,>10}" -f "project_rebuild_cached", "SKIP")
        }
    }
}

# --- microbench: render-loop rows -----------------------------------------
$benchSource = Join-Path $repo "scripts/bench/debugger_bench.cpp"
$benchExe = Join-Path $BuildDir "bench/debugger_bench.exe"
if (-not $SkipMicrobench -and (Test-Path $benchSource)) {
    $cl = Get-Command cl.exe -ErrorAction SilentlyContinue
    $libDir = Join-Path $BuildDir "debugger/surface/$Config"
    $krcDir = Join-Path $BuildDir "krc/$Config"
    $libs = @(
        (Join-Path $libDir "krdbg_ui.lib"),
        (Join-Path $libDir "krdbg_kdbg.lib"),
        (Join-Path $libDir "krdbg_host.lib"),
        (Join-Path $libDir "krdbg_platform_null.lib"),
        (Join-Path $libDir "krdbg_core.lib"),
        (Join-Path $krcDir "krc-debug.lib"),
        (Join-Path $krcDir "krc-toolchain.lib")
    )
    $missing = $libs | Where-Object { -not (Test-Path $_) }
    if ($null -eq $cl) {
        Write-Host "bench: SKIP microbench — cl.exe is not on PATH (open a Developer PowerShell)."
    } elseif ($missing.Count -gt 0) {
        Write-Host "bench: SKIP microbench — missing libraries: $($missing -join ', ')"
    } else {
        $includeArgs = @(
            (Join-Path $repo "debugger/include"),
            (Join-Path $repo "debugger/src/core"),
            (Join-Path $repo "debugger/src/host"),
            (Join-Path $repo "debugger/src/ui"),
            (Join-Path $repo "debugger/tests"),
            (Join-Path $repo "krc/include")
        ) | ForEach-Object { "/I"; $_ }
        $benchOutDir = Join-Path $BuildDir "bench"
        New-Item -ItemType Directory -Force -Path $benchOutDir | Out-Null
        $compileArgs = @("/nologo", "/std:c++20", "/EHsc", "/utf-8", "/MDd", "/Zi",
                         "/D_DEBUG", "/DWIN32", "/D_WINDOWS") + $includeArgs +
                       @("/Fe:$benchExe", "/Fo:$benchOutDir\\", $benchSource) +
                       @("/link") + $libs +
                       @("kernel32.lib", "user32.lib", "gdi32.lib", "shell32.lib",
                         "ole32.lib", "oleaut32.lib", "uuid.lib", "comdlg32.lib",
                         "advapi32.lib")
        & $cl.Source @compileArgs *> $null
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path $benchExe)) {
            Write-Host "bench: SKIP microbench — compiling the harness failed."
        } else {
            Write-Host ""
            Write-Host "microbench rows ($Iterations frames/sample, Debug build)"
            $tsv = Join-Path $work "microbench.tsv"
            & $benchExe --iterations $Iterations --work $work --tsv $tsv | Out-Null
            if (Test-Path $tsv) {
                foreach ($line in Get-Content $tsv) {
                    $parts = $line -split "`t"
                    if ($parts.Count -ge 2) {
                        Add-Row $parts[0] ([double]$parts[1] / 1e6) "ms/frame"
                    }
                }
            }
        }
    }
}

if ($rows.Count -gt 0 -and -not [string]::IsNullOrWhiteSpace($Out)) {
    $rows | ForEach-Object {
        "{0}`t{1:N2}`t{2}" -f $_.Name, $_.Value, $_.Unit
    } | Set-Content -Path $Out
    Write-Host ""
    Write-Host "bench: wrote $Out"
}
