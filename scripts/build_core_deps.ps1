$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$muDir = Join-Path $root "thirdparty\mupdf-1.28.7-source"
$buildDir = Join-Path $root "build"
$objDir = Join-Path $buildDir "obj_nirocore_deps"
$outLib = Join-Path $buildDir "libnirocore_deps.lib"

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

if (-not (Test-Path (Join-Path $muDir "thirdparty\zlib\zlib.h"))) {
    throw "Dependencies not found at $muDir. Run scripts/fetch_mupdf.ps1 first."
}

New-Item -ItemType Directory -Path $buildDir, $objDir -Force | Out-Null

# Strictly zlib + FreeType slim + libjpeg (NO MuPDF, NO jbig2dec, NO openjpeg)
$ltXml = [xml](Get-Content (Join-Path $muDir "platform\win32\libthirdparty.vcxproj"))
$tpKeep = @("zlib", "freetype", "libjpeg")
$files = @()
foreach ($node in $ltXml.Project.ItemGroup.ClCompile) {
    $inc = $node.Include
    if (-not $inc) { continue }
    $matched = $false
    foreach ($k in $tpKeep) {
        if ($inc -like "*\thirdparty\$k\*") { $matched = $true; break }
    }
    if (-not $matched) { continue }
    $full = [System.IO.Path]::GetFullPath((Join-Path "$muDir\platform\win32" $inc))
    if (Test-Path $full) { $files += $full }
}
$jmemnobs = Join-Path $muDir "thirdparty\libjpeg\jmemnobs.c"
if (Test-Path $jmemnobs) { $files += $jmemnobs }
$files = $files | Sort-Object -Unique

Write-Host "=== Building libnirocore_deps ($($files.Count) files: zlib + freetype slim + libjpeg) ==="

$rspPath = Join-Path $buildDir "nirocore_deps.rsp"
$lines = @(
    "/MT", "/O2", "/Oi", "/Gy", "/MP", "/TC", "/W0",
    "/DWIN64", "/DNDEBUG", "/D_CRT_SECURE_NO_WARNINGS",
    "/DFT2_BUILD_LIBRARY", "/DHAVE_STDINT_H",
    "/DFT_CONFIG_MODULES_H=\`"slimftmodules.h\`"",
    "/DFT_CONFIG_OPTIONS_H=\`"slimftoptions.h\`"",
    "/I`"$muDir\scripts\freetype`"",
    "/I`"$muDir\scripts\libjpeg`"",
    "/I`"$muDir\thirdparty\zlib`"",
    "/I`"$muDir\thirdparty\freetype\include`"",
    "/I`"$muDir\thirdparty\freetype\include\freetype`"",
    "/I`"$muDir\thirdparty\libjpeg`"",
    "/Fo`"$objDir\\`"",
    "/Fd`"$objDir\nirocore_deps.pdb`"",
    "/c"
) + ($files | ForEach-Object { "`"$_`"" })
[System.IO.File]::WriteAllLines($rspPath, $lines, [System.Text.Encoding]::ASCII)

$batPath = Join-Path $buildDir "build_nirocore_deps.bat"
$bat = @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
cl.exe /nologo @"$rspPath"
if errorlevel 1 exit /b 1
lib.exe /nologo /OUT:"$outLib" "$objDir\*.obj"
if errorlevel 1 exit /b 1
"@
[System.IO.File]::WriteAllText($batPath, $bat, [System.Text.Encoding]::ASCII)
cmd.exe /c "`"$batPath`""
if ($LASTEXITCODE -ne 0) {
    throw "Build failed for libnirocore_deps (exit $LASTEXITCODE)"
}

$sizeMb = [Math]::Round((Get-Item $outLib).Length / 1MB, 2)
Write-Host "-> $outLib ($sizeMb MB)"
