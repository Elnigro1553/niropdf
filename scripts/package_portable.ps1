$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $root "build"
$stageDir = Join-Path $buildDir "portable_stage"
$zipPath = Join-Path $buildDir "NiroPdf-Native-win-x64.zip"

$exe = Join-Path $buildDir "niropdf.exe"
if (-not (Test-Path $exe)) {
    throw "niropdf.exe not found at $exe. Run scripts/build_app.ps1 first."
}

if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }

New-Item -ItemType Directory -Path $stageDir -Force | Out-Null
Copy-Item $exe (Join-Path $stageDir "niropdf.exe") -Force
$fbExe = Join-Path $buildDir "niro_fallback.exe"
if (Test-Path $fbExe) { Copy-Item $fbExe (Join-Path $stageDir "niro_fallback.exe") -Force }
Copy-Item (Join-Path $root "assets\perrolibro.ico") (Join-Path $stageDir "perrolibro.ico") -Force
Copy-Item (Join-Path $root "README.md") (Join-Path $stageDir "README.md") -Force

Compress-Archive -Path "$stageDir\*" -DestinationPath $zipPath -CompressionLevel Optimal
Remove-Item $stageDir -Recurse -Force

$zipMb = [Math]::Round((Get-Item $zipPath).Length / 1MB, 2)
Write-Host "=== PACKAGED $zipPath ($zipMb MB) ==="
