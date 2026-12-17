# Checks that a staged trial tree's text is canonical LF (no CR bytes and a
# final LF), skipping binary assets by extension and the generated
# examples/build output. G-248: stage.ps1 normalizes the tree; this is the
# independent evidence check (C:\kr and rehearsal trees).
#
#   pwsh -File scripts/release-trial/check-tree-lf.ps1 -Root C:\kr
param(
    [string]$Root = 'C:\kr'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path $Root).Path
$binaryExtensions = @(
    '.a', '.bin', '.dll', '.exe', '.gif', '.ico', '.jpg', '.kro', '.kr32',
    '.kr216', '.kr232', '.lib', '.meta', '.o', '.obj', '.otf', '.pdb', '.png',
    '.ppm', '.so', '.sym', '.ttc', '.ttf', '.wav', '.woff', '.woff2', '.zip')
$checked = 0
$bad = @()
foreach ($file in (Get-ChildItem -LiteralPath $root -Recurse -File -Force)) {
    $rel = [System.IO.Path]::GetRelativePath($root, $file.FullName).Replace('\', '/')
    if ($rel.StartsWith('examples/build/', [System.StringComparison]::OrdinalIgnoreCase)) { continue }
    if ($binaryExtensions -contains $file.Extension.ToLowerInvariant()) { continue }
    $checked++
    $bytes = [System.IO.File]::ReadAllBytes($file.FullName)
    if ([Array]::IndexOf($bytes, [byte]13) -ge 0) {
        $bad += "$rel (CR byte)"
    } elseif ($bytes.Length -gt 0 -and $bytes[$bytes.Length - 1] -ne 10) {
        $bad += "$rel (no final LF)"
    }
}
if ($bad.Count -gt 0) {
    $bad | Select-Object -First 20 | ForEach-Object { Write-Host "  non-LF: $_" }
    throw "check-tree-lf: $($bad.Count) of $checked text file(s) are not canonical LF under $root"
}
Write-Host "check-tree-lf: $checked text file(s) are canonical LF (binary assets and generated examples/build excluded) under $root"
