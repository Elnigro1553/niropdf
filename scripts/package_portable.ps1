param(
    [string]$BinDir = ""
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $root "build"
$srcBinDir = if ($BinDir) {
    if ([System.IO.Path]::IsPathRooted($BinDir)) { $BinDir } else { Join-Path $root $BinDir }
} else {
    $buildDir
}
$stageDir = Join-Path $buildDir "portable_stage"
$zipPath = Join-Path $buildDir "NiroPdf-Native-win-x64.zip"

$exe = Join-Path $srcBinDir "niropdf.exe"
$fbExe = Join-Path $srcBinDir "niro_fallback.exe"
if (-not (Test-Path $exe)) {
    throw "niropdf.exe not found at $exe. Run scripts/build_app.ps1 first."
}
if (-not (Test-Path $fbExe)) {
    throw "niro_fallback.exe not found at $fbExe. Run scripts/build_app.ps1 first."
}

if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }

New-Item -ItemType Directory -Path $stageDir -Force | Out-Null
Copy-Item $exe (Join-Path $stageDir "niropdf.exe") -Force
Copy-Item $fbExe (Join-Path $stageDir "niro_fallback.exe") -Force
$sigDll = Join-Path $srcBinDir "niro_sig.dll"
if (Test-Path $sigDll) { Copy-Item $sigDll (Join-Path $stageDir "niro_sig.dll") -Force }
Copy-Item (Join-Path $root "assets\perrolibro.ico") (Join-Path $stageDir "perrolibro.ico") -Force
Copy-Item (Join-Path $root "README.md") (Join-Path $stageDir "README.md") -Force
Copy-Item (Join-Path $root "LICENSE") (Join-Path $stageDir "LICENSE") -Force
Copy-Item (Join-Path $root "THIRD_PARTY_NOTICES.md") (Join-Path $stageDir "THIRD_PARTY_NOTICES.md") -Force

Compress-Archive -Path "$stageDir\*" -DestinationPath $zipPath -CompressionLevel Optimal
Remove-Item $stageDir -Recurse -Force

$zipMb = [Math]::Round((Get-Item $zipPath).Length / 1MB, 2)
Write-Host "=== PACKAGED $zipPath ($zipMb MB) from $srcBinDir ==="
