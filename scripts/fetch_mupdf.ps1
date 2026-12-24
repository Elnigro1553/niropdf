$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$thirdparty = Join-Path $root "thirdparty"
$tarball = Join-Path $thirdparty "mupdf-1.28.7-source.tar.gz"
$extractDir = Join-Path $thirdparty "mupdf-1.28.7-source"
$url = "https://github.com/ArtifexSoftware/mupdf-downloads/releases/download/1.28.7/mupdf-1.28.7-source.tar.gz"

New-Item -ItemType Directory -Path $thirdparty -Force | Out-Null

if (Test-Path (Join-Path $extractDir "include\mupdf\fitz.h")) {
    Write-Host "MuPDF 1.28.7 already extracted at $extractDir"
    exit 0
}

if (-not (Test-Path $tarball) -or (Get-Item $tarball).Length -lt 60000000) {
    Write-Host "Downloading MuPDF 1.28.7 source (~66 MB)..."
    curl.exe -fL --retry 3 --retry-delay 2 -o $tarball $url
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to download MuPDF tarball (exit $LASTEXITCODE)"
    }
}

Write-Host "Extracting MuPDF 1.28.7..."
tar.exe -xzf $tarball -C $thirdparty --exclude "*/thirdparty/freeglut/*" --exclude "*/thirdparty/zxing-cpp/*"
if ($LASTEXITCODE -ne 0) {
    throw "Failed to extract MuPDF tarball (exit $LASTEXITCODE)"
}

if (-not (Test-Path (Join-Path $extractDir "include\mupdf\fitz.h"))) {
    throw "Extraction finished but include\mupdf\fitz.h not found under $extractDir"
}

Write-Host "Done: $extractDir"
