$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$muDir = Join-Path $root "thirdparty\mupdf-1.28.7-source"
$buildDir = Join-Path $root "build"
$objRoot = Join-Path $buildDir "obj_mupdf"

function Find-VcVars64 {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $inst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($inst) {
            $cand = Join-Path ($inst | Select-Object -First 1).Trim() "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path $cand) { return $cand }
        }
    }
    $fallbacks = @(
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    )
    foreach ($f in $fallbacks) {
        if (Test-Path $f) { return $f }
    }
    throw "No se encontro vcvars64.bat. Instala Visual Studio 2022 (o Build Tools) con C++ x64."
}

$vcvars = Find-VcVars64
Write-Host "Using MSVC environment: $vcvars"

if (-not (Test-Path (Join-Path $muDir "include\mupdf\fitz.h"))) {
    throw "MuPDF source not found at $muDir. Run scripts/fetch_mupdf.ps1 first."
}

New-Item -ItemType Directory -Path $buildDir, $objRoot -Force | Out-Null

# Helper to invoke cl.exe / lib.exe via vcvars64 using a temporary .rsp file
function Invoke-MsvcBatch {
    param(
        [string]$Label,
        [string[]]$Files,
        [string]$OutObjDir,
        [string[]]$Flags,
        [string]$OutLib
    )
    New-Item -ItemType Directory -Path $OutObjDir -Force | Out-Null
    Write-Host "=== Building $Label ($($Files.Count) files) ==="

    $rspPath = Join-Path $buildDir "$Label.rsp"
    $lines = [System.Collections.Generic.List[string]]::new()
    foreach ($fl in $Flags) { $lines.Add($fl) }
    $lines.Add("/Fo`"$OutObjDir\\`"")
    $lines.Add("/Fd`"$OutObjDir\\$Label.pdb`"")
    $lines.Add("/c")
    foreach ($f in $Files) {
        $lines.Add("`"$f`"")
    }
    [System.IO.File]::WriteAllLines($rspPath, $lines, [System.Text.Encoding]::ASCII)

    $batPath = Join-Path $buildDir "$Label.bat"
    $bat = @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
cl.exe /nologo @"$rspPath"
if errorlevel 1 exit /b 1
lib.exe /nologo /OUT:"$OutLib" "$OutObjDir\*.obj"
if errorlevel 1 exit /b 1
"@
    [System.IO.File]::WriteAllText($batPath, $bat, [System.Text.Encoding]::ASCII)
    cmd.exe /c "`"$batPath`""
    if ($LASTEXITCODE -ne 0) {
        throw "Build failed for $Label (exit $LASTEXITCODE)"
    }
    $sizeMb = [Math]::Round((Get-Item $OutLib).Length / 1MB, 2)
    Write-Host "-> $OutLib ($sizeMb MB)"
}

# 1. Parse libthirdparty.vcxproj for strictly PDF-needed libraries
$ltXml = [xml](Get-Content (Join-Path $muDir "platform\win32\libthirdparty.vcxproj"))
$tpKeep = @("zlib", "freetype", "libjpeg", "jbig2dec", "openjpeg")
$tpFiles = @()
foreach ($node in $ltXml.Project.ItemGroup.ClCompile) {
    $inc = $node.Include
    if (-not $inc) { continue }
    $matched = $false
    foreach ($k in $tpKeep) {
        if ($inc -like "*\thirdparty\$k\*") { $matched = $true; break }
    }
    if (-not $matched) { continue }
    $full = [System.IO.Path]::GetFullPath((Join-Path "$muDir\platform\win32" $inc))
    if (Test-Path $full) { $tpFiles += $full }
}
$tpFiles = $tpFiles | Sort-Object -Unique

# Deduplicate object filenames if any two source files share the same basename
$tpDupes = $tpFiles | Group-Object { [System.IO.Path]::GetFileNameWithoutExtension($_) } | Where-Object { $_.Count -gt 1 }
if ($tpDupes) {
    Write-Host "WARNING duplicate thirdparty basenames: $($tpDupes.Name -join ', ')"
}

$commonIncludes = @(
    "/I`"$muDir\include`"",
    "/I`"$muDir\include\mupdf`"",
    "/I`"$muDir\scripts\freetype`"",
    "/I`"$muDir\scripts\libjpeg`"",
    "/I`"$muDir\thirdparty\zlib`"",
    "/I`"$muDir\thirdparty\freetype\include`"",
    "/I`"$muDir\thirdparty\freetype\include\freetype`"",
    "/I`"$muDir\thirdparty\libjpeg`"",
    "/I`"$muDir\thirdparty\jbig2dec`"",
    "/I`"$muDir\thirdparty\openjpeg\src\lib\openjp2`""
)

$tpFlags = @(
    "/MT", "/O2", "/Oi", "/Gy", "/MP", "/TC", "/W0",
    "/DWIN64", "/DNDEBUG", "/D_CRT_SECURE_NO_WARNINGS",
    "/DFT2_BUILD_LIBRARY", "/DOPJ_STATIC", "/DHAVE_STDINT_H",
    "/DFT_CONFIG_MODULES_H=\`"slimftmodules.h\`"",
    "/DFT_CONFIG_OPTIONS_H=\`"slimftoptions.h\`"",
    "/Dverbose=-1"
) + $commonIncludes

Invoke-MsvcBatch -Label "libthirdparty_stripped" `
    -Files $tpFiles `
    -OutObjDir (Join-Path $objRoot "thirdparty") `
    -Flags $tpFlags `
    -OutLib (Join-Path $buildDir "libthirdparty_stripped.lib")

# 2. Base14 embedded URW fonts only (from generated/resources/fonts/urw/*.cff.c)
$fontFiles = Get-ChildItem (Join-Path $muDir "generated\resources\fonts\urw") -Filter "*.cff.c" |
    Sort-Object Name | ForEach-Object { $_.FullName }

$fontFlags = @("/MT", "/O2", "/Gy", "/MP", "/TC", "/W0", "/DWIN64", "/DNDEBUG")

Invoke-MsvcBatch -Label "libresources_base14" `
    -Files $fontFiles `
    -OutObjDir (Join-Path $objRoot "fonts") `
    -Flags $fontFlags `
    -OutLib (Join-Path $buildDir "libresources_base14.lib")

# 3. Parse libmupdf.vcxproj for source/fitz + source/pdf (stripped: PDF only)
$lmXml = [xml](Get-Content (Join-Path $muDir "platform\win32\libmupdf.vcxproj"))
$muFiles = @()
$excludeNames = @(
    "output-docx.c", "output-pdfocr.c", "ocr-device.c",
    "barcode.c", "unlibarchive.c"
)
foreach ($node in $lmXml.Project.ItemGroup.ClCompile) {
    $inc = $node.Include
    if (-not $inc) { continue }
    if ($inc -notlike "*\source\fitz\*" -and $inc -notlike "*\source\pdf\*") { continue }
    $baseName = [System.IO.Path]::GetFileName($inc)
    if ($excludeNames -contains $baseName) { continue }
    $full = [System.IO.Path]::GetFullPath((Join-Path "$muDir\platform\win32" $inc))
    if (Test-Path $full) { $muFiles += $full }
}
$muFiles = $muFiles | Sort-Object -Unique

$muDupes = $muFiles | Group-Object { [System.IO.Path]::GetFileNameWithoutExtension($_) } | Where-Object { $_.Count -gt 1 }
if ($muDupes) {
    Write-Host "WARNING duplicate mupdf basenames: $($muDupes.Name -join ', ')"
}

$muFlags = @(
    "/MT", "/O2", "/Oi", "/Gy", "/MP", "/TC", "/W1",
    "/wd4100", "/wd4130", "/wd4200", "/wd4706", "/wd4244", "/wd4267", "/wd4996",
    "/DWIN64", "/DNDEBUG", "/D_CRT_SECURE_NO_WARNINGS",
    "/DOPJ_STATIC", "/DOCR_DISABLED",
    "/DFZ_ENABLE_PDF=1",
    "/DFZ_ENABLE_XPS=0",
    "/DFZ_ENABLE_SVG=0",
    "/DFZ_ENABLE_CBZ=0",
    "/DFZ_ENABLE_IMG=0",
    "/DFZ_ENABLE_HTML=0",
    "/DFZ_ENABLE_HTML_ENGINE=0",
    "/DFZ_ENABLE_MD=0",
    "/DFZ_ENABLE_EPUB=0",
    "/DFZ_ENABLE_FB2=0",
    "/DFZ_ENABLE_MOBI=0",
    "/DFZ_ENABLE_TXT=0",
    "/DFZ_ENABLE_OFFICE=0",
    "/DFZ_ENABLE_OCR_OUTPUT=0",
    "/DFZ_ENABLE_DOCX_OUTPUT=0",
    "/DFZ_ENABLE_ODT_OUTPUT=0",
    "/DFZ_ENABLE_JS=0",
    "/DFZ_ENABLE_BARCODE=0",
    "/DFZ_ENABLE_BROTLI=0",
    "/DFZ_ENABLE_HYPHEN=0",
    "/DFZ_ENABLE_ICC=0",
    "/DFZ_ENABLE_SPOT_RENDERING=0",
    "/DFZ_PLOTTERS_N=0",
    "/DFZ_PLOTTERS_G=1",
    "/DFZ_PLOTTERS_RGB=1",
    "/DFZ_PLOTTERS_CMYK=1",
    "/DTOFU=1",
    "/DTOFU_CJK=1",
    "/DTOFU_EMOJI=1",
    "/DTOFU_HISTORIC=1",
    "/DTOFU_SYMBOL=1",
    "/DTOFU_SIL=1"
) + $commonIncludes

Invoke-MsvcBatch -Label "libmupdf_stripped" `
    -Files $muFiles `
    -OutObjDir (Join-Path $objRoot "mupdf") `
    -Flags $muFlags `
    -OutLib (Join-Path $buildDir "libmupdf_stripped.lib")

Write-Host "=== ALL MUPDF STRIPPED LIBRARIES BUILT SUCCESSFULLY ==="
