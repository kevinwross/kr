# Builds and runs the portable examples and the scripted games on all three
# targets of a staged release-layout tree.
#
#   pwsh -File scripts/release-trial/examples-matrix.ps1 -Root C:\kr -Out build/release-trial/examples-matrix.md
#
# Outputs go to <root>/examples/build/<target>/ (generated). The script links the
# prebuilt runtime objects that runtime/build.ps1 stages, exactly as the
# examples/README.md recipes do. The game fixtures come from the repository's
# krc/tests/fixtures/games; the short startrek transcript is written under
# <root>/examples/build/.
param(
    [string]$Root = 'C:\kr',
    [string]$Out = '',
    [string]$FixtureRoot = '',
    # Known failures to record without failing the run, written "name:target"
    # (for example "types.c:kr216").
    [string[]]$Allow = @()
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path $Root)) { throw "examples-matrix: root not found: $Root" }
$root = (Resolve-Path $Root).Path
# Resolve relative -Out/-FixtureRoot before changing directory to the trial
# root: callers run this from the repository root and pass repository-relative
# output paths.
if ($Out -and -not [System.IO.Path]::IsPathRooted($Out)) {
    $Out = Join-Path (Get-Location).Path $Out
}
if (-not $FixtureRoot) {
    $FixtureRoot = Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'krc\tests\fixtures\games'
} elseif (-not [System.IO.Path]::IsPathRooted($FixtureRoot)) {
    $FixtureRoot = Join-Path (Get-Location).Path $FixtureRoot
}
if (-not (Test-Path $FixtureRoot)) { throw "examples-matrix: fixture root not found: $FixtureRoot" }
Set-Location $root

$krc = Join-Path $root 'bin\krc.exe'
$krld = Join-Path $root 'bin\krld.exe'
$sys = Join-Path $root 'share\krc\sysroot'
$rt216 = @('crt0.kro', 'syscalls.kro', 'eh.kro', 'libc.kro', 'display.kro', 'printf_standard.kro') |
    ForEach-Object { Join-Path $sys "kr216\lib\prebuilt\$_" }
$pre232 = Join-Path $sys 'kr232\lib\debug-runtime\prebuilt'
$far232 = Get-ChildItem (Join-Path $sys 'kr232\lib\debug-runtime\far\*.kro') | ForEach-Object FullName
$rt232 = @((Join-Path $pre232 'crt0.kro'), (Join-Path $pre232 'libc_full.kro'),
    (Join-Path $pre232 'fileio_full.kro'), (Join-Path $pre232 'eh.kro')) + $far232
$rt32 = @('share\krc\sysroot\kr32\lib\libkrcrt.kro', 'share\krc\sysroot\kr32\lib\display.kro',
    'share\krc\sysroot\kr32\lib\display_call.s', 'runtime\kr32\crt0.s', 'runtime\kr32\fileio.s',
    'runtime\kr32\eh.s')
$maxSteps = '50000000'

$examples = @(
    'helloworld.cpp', 'hello-class.cpp', 'hello.c', 'members.cpp', 'balanced-tree.cpp',
    'sleep-print.cpp', 'types.c', 'floats.c', 'varargs.c', 'cxx_libc.cpp', 'exceptions.cpp',
    'binarytree.c', 'strings.c', 'containers.cpp', 'virtual.cpp',
    'blackjack.cpp', 'tictactoe.cpp', 'startrek.cpp'
)
$games = @{
    'tictactoe.cpp' = @{ Input = 'tictactoe.txt'; Expected = 'The computer wins[.].*Thanks for playing[.]' }
    'blackjack.cpp' = @{ Input = 'blackjack.txt'; Expected = 'Bet doubled to .20[.]00.*Dealer busts[.] You win[.]' }
    'startrek.cpp'  = @{ Input = 'startrek-short.txt'; Expected = 'Klingons remaining 20.*Status report.*Shields now at 100.*You have resigned' }
}
# The short startrek transcript is the portable check; the 13-command fixture
# stays with the repository tests for KR32 (G-234 records the page limit).
$shortStartrek = @('com', '1', 'she', '100', 'xxx')
$shortPath = Join-Path $root 'examples\build\startrek-short.txt'
New-Item -ItemType Directory -Force -Path (Split-Path $shortPath -Parent) | Out-Null
Set-Content -LiteralPath $shortPath -Value ($shortStartrek -join "`n") -Encoding ascii

function Invoke-Target([string]$target, [string]$name, [string]$inputFile) {
    $stem = [IO.Path]::GetFileNameWithoutExtension($name)
    $work = Join-Path $root "examples\build\$target"
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    $src = Join-Path $root "examples\$name"
    # Each element needs its own parentheses: the comma operator binds tighter
    # than + and would otherwise build one concatenated string.
    $common = @(('--source-root=' + $root), ('--sysroot=' + $sys), $src)
    $image = $null
    if ($target -eq 'kr32') {
        & $krc -c --target=kr32 @common -o (Join-Path $work "$stem.kro") 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0) { return [pscustomobject]@{ Target = $target; Exit = 'compile'; Ok = $false; Output = '' } }
        $image = Join-Path $work "$stem.kr32"
        & $krld (Join-Path $work "$stem.kro") @rt32 -o $image 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0) { return [pscustomobject]@{ Target = $target; Exit = 'link'; Ok = $false; Output = '' } }
    } elseif ($target -eq 'kr216') {
        & $krc -c --target=kr216 @common -o (Join-Path $work "$stem.kro") 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0) { return [pscustomobject]@{ Target = $target; Exit = 'compile'; Ok = $false; Output = '' } }
        $image = Join-Path $work "$stem.kr216"
        & $krld --gc-sections @rt216 (Join-Path $work "$stem.kro") -o $image 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0) { return [pscustomobject]@{ Target = $target; Exit = 'link'; Ok = $false; Output = '' } }
    } else {
        & $krc -c --target=kr232 --far-calls @common -I (Join-Path $sys 'kr232\include') `
            -o (Join-Path $work "$stem.o") 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0) { return [pscustomobject]@{ Target = $target; Exit = 'compile'; Ok = $false; Output = '' } }
        $image = Join-Path $work "$stem.kr232"
        & $krld --entry=_start (Join-Path $work "$stem.o") @rt232 --gc-sections -o $image 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0) { return [pscustomobject]@{ Target = $target; Exit = 'link'; Ok = $false; Output = '' } }
    }
    $vm = Join-Path $root "bin\$target.exe"
    $vmArgs = @('vm', $image, '--display', 'null', '--max-steps', $maxSteps)
    if ($target -ne 'kr32') { $vmArgs += @('--dump', 'display') }
    if ($inputFile) { $vmArgs += @('--display-inputfile', $inputFile) }
    $output = & $vm @vmArgs 2>&1 | Out-String
    $status = $LASTEXITCODE
    $flat = ($output -replace "`r", '') -replace "`n", '|'
    Set-Content -LiteralPath (Join-Path $work "$stem.run.log") -Value $output -Encoding utf8
    return [pscustomobject]@{ Target = $target; Exit = "exit $status"; Ok = $true; Output = $flat }
}

# Expected exit status; every other portable example returns 0.
$expectedStatus = @{
    'hello-class.cpp' = 'exit 42'; 'exceptions.cpp' = 'exit 42';
    'containers.cpp' = 'exit 42'; 'virtual.cpp' = 'exit 42'
}
$mismatches = @()
$rows = @()
foreach ($name in $examples) {
    $game = $games[$name]
    $inputFile = $null
    if ($game) {
        if ($name -eq 'startrek.cpp') { $inputFile = $shortPath }
        else { $inputFile = Join-Path $FixtureRoot $game.Input }
    }
    $result = @{}
    foreach ($target in @('kr32', 'kr216', 'kr232')) {
        $result[$target] = Invoke-Target $target $name $inputFile
    }
    $regex = @{}
    if ($game) {
        foreach ($target in @('kr32', 'kr216', 'kr232')) {
            $regex[$target] = ($result[$target].Ok -and $result[$target].Output -match $game.Expected)
        }
    }
    $want = if ($expectedStatus.ContainsKey($name)) { $expectedStatus[$name] } else { 'exit 0' }
    foreach ($target in @('kr32', 'kr216', 'kr232')) {
        $ok = ($result[$target].Exit -eq $want) -and (-not $game -or $regex[$target])
        if (-not $ok) { $mismatches += "$name/$target" }
    }
    $rows += [pscustomobject]@{
        Example = $name
        KR32 = $result.kr32.Exit
        KR216 = $result.kr216.Exit
        KR232 = $result.kr232.Exit
        GameRegex = if ($game) { "32=$($regex.kr32) 216=$($regex.kr216) 232=$($regex.kr232)" } else { '' }
    }
}

$table = $rows | Format-Table -AutoSize | Out-String -Width 240
Write-Host $table
$rows | ConvertTo-Csv -NoTypeInformation | Set-Content -LiteralPath (Join-Path $root 'examples\build\matrix.csv')
if ($Out) {
    $lines = @('# Examples matrix', '', "Root: ``$root``", '', '| Example | kr32 | kr216 | kr232 | Game regex |', '|---|---|---|---|---|')
    foreach ($row in $rows) {
        $lines += "| ``$($row.Example)`` | $($row.KR32) | $($row.KR216) | $($row.KR232) | $($row.GameRegex) |"
    }
    if ($mismatches.Count) { $lines += @('', "Mismatches: $($mismatches -join ', ')") }
    else { $lines += @('', 'All 18 examples match their expected status; all scripted games match.') }
    Set-Content -LiteralPath $Out -Value ($lines -join "`n") -Encoding utf8
}
if ($mismatches.Count) { Write-Host "examples-matrix: mismatches: $($mismatches -join ', ')" }
$unexpected = @($mismatches | Where-Object { $Allow -notcontains $_ })
if ($unexpected.Count) {
    throw "examples-matrix: unexpected failures: $($unexpected -join ', ')"
}
