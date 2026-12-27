param(
    [string]$OutExePath = ""
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$muDir = Join-Path $root "thirdparty\mupdf-1.28.7-source"
$srcDir = Join-Path $root "src"
$buildDir = Join-Path $root "build"
$objDir = Join-Path $buildDir "obj_app"
$fbObjDir = Join-Path $buildDir "obj_fallback"

$outExe = if ($OutExePath) {
    if ([System.IO.Path]::IsPathRooted($OutExePath)) { $OutExePath } else { Join-Path $root $OutExePath }
} else {
    Join-Path $buildDir "niropdf.exe"
}
$outDir = Split-Path -Parent $outExe
$fbExe = Join-Path $outDir "niro_fallback.exe"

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

if (-not (Test-Path (Join-Path $buildDir "libnirocore_deps.lib"))) {
    throw "libnirocore_deps.lib not found. Run scripts/build_core_deps.ps1 first."
}

New-Item -ItemType Directory -Path $objDir, $fbObjDir, $outDir -Force | Out-Null
Remove-Item "$objDir\*.obj" -Force -ErrorAction SilentlyContinue
Remove-Item "$fbObjDir\*.obj" -Force -ErrorAction SilentlyContinue

# 1. Main executable: niropdf.exe (NiroCore zero-copy + FreeType slim + libjpeg + zlib — ZERO MuPDF!)
$mainCFiles = Get-ChildItem $srcDir -Recurse -Filter "*.c" |
    Where-Object { $_.Name -ne "fallback_worker.c" -and $_.Name -ne "niro_sig.c" } |
    Sort-Object FullName | ForEach-Object { "`"$($_.FullName)`"" }

$rspPath = Join-Path $buildDir "app.rsp"
$lines = @(
    "/nologo",
    "/TC", "/std:c17", "/utf-8", "/W4", "/wd4996", "/wd4200", "/wd4100",
    "/MT", "/O2", "/Oi", "/Gy", "/GL", "/GS", "/guard:cf", "/MP",
    "/DNDEBUG", "/DWIN64", "/DUNICODE", "/D_UNICODE",
    "/I`"$srcDir`"",
    "/I`"$srcDir\core`"",
    "/I`"$srcDir\core\pdf`"",
    "/I`"$srcDir\core\render`"",
    "/I`"$srcDir\core\engine`"",
    "/I`"$srcDir\fallback`"",
    "/I`"$srcDir\plugins\sig`"",
    "/I`"$srcDir\ui`"",
    "/I`"$srcDir\ui\sidebar`"",
    "/I`"$srcDir\ui\app`"",
    "/I`"$srcDir\app`"",
    "/I`"$srcDir\app\storage`"",
    "/I`"$srcDir\app\tests`"",
    "/I`"$muDir\scripts\freetype`"",
    "/I`"$muDir\scripts\libjpeg`"",
    "/I`"$muDir\thirdparty\zlib`"",
    "/I`"$muDir\thirdparty\freetype\include`"",
    "/I`"$muDir\thirdparty\libjpeg`"",
    "/Fo`"$objDir\\`"",
    "/c"
) + $mainCFiles
[System.IO.File]::WriteAllLines($rspPath, $lines, [System.Text.Encoding]::ASCII)

$resFile = Join-Path $buildDir "app.res"
$rcFile = Join-Path $srcDir "app.rc"
$linkRsp = Join-Path $buildDir "app_link.rsp"
$linkLines = @(
    "/nologo",
    "/SUBSYSTEM:WINDOWS",
    "/ENTRY:wWinMainCRTStartup",
    "/LTCG", "/OPT:REF", "/OPT:ICF",
    "/GUARD:CF", "/DYNAMICBASE", "/NXCOMPAT", "/HIGHENTROPYVA", "/CETCOMPAT",
    "/OUT:`"$outExe`"",
    "`"$objDir\*.obj`"",
    "`"$resFile`"",
    "`"$buildDir\libnirocore_deps.lib`"",
    "kernel32.lib", "user32.lib", "gdi32.lib", "comdlg32.lib", "comctl32.lib",
    "shell32.lib", "advapi32.lib", "psapi.lib"
)
[System.IO.File]::WriteAllLines($linkRsp, $linkLines, [System.Text.Encoding]::ASCII)

# 2. Sandboxed fallback worker: niro_fallback.exe (stripped MuPDF, spawned lazily on demand)
$fbResFile = Join-Path $buildDir "fallback.res"
$fbRcFile = Join-Path $srcDir "fallback\fallback.rc"
$fbRsp = Join-Path $buildDir "fallback.rsp"
$fbLines = @(
    "/nologo",
    "/TC", "/std:c17", "/utf-8", "/W4", "/wd4996", "/wd4200", "/wd4100",
    "/MT", "/O2", "/Oi", "/Gy", "/GL", "/GS", "/guard:cf",
    "/DNDEBUG", "/DWIN64", "/DUNICODE", "/D_UNICODE",
    "/I`"$srcDir`"",
    "/I`"$srcDir\fallback`"",
    "/I`"$muDir\include`"",
    "/Fo`"$fbObjDir\\`"",
    "/c",
    "`"$srcDir\fallback\fallback_worker.c`""
)
[System.IO.File]::WriteAllLines($fbRsp, $fbLines, [System.Text.Encoding]::ASCII)

$fbLinkRsp = Join-Path $buildDir "fallback_link.rsp"
$fbLinkLines = @(
    "/nologo",
    "/SUBSYSTEM:WINDOWS",
    "/ENTRY:wWinMainCRTStartup",
    "/LTCG", "/OPT:REF", "/OPT:ICF",
    "/GUARD:CF", "/DYNAMICBASE", "/NXCOMPAT", "/HIGHENTROPYVA", "/CETCOMPAT",
    "/OUT:`"$fbExe`"",
    "`"$fbObjDir\*.obj`"",
    "`"$fbResFile`"",
    "`"$buildDir\libmupdf_stripped.lib`"",
    "`"$buildDir\libthirdparty_stripped.lib`"",
    "`"$buildDir\libresources_base14.lib`"",
    "kernel32.lib", "user32.lib", "gdi32.lib", "advapi32.lib", "psapi.lib"
)
[System.IO.File]::WriteAllLines($fbLinkRsp, $fbLinkLines, [System.Text.Encoding]::ASCII)

$sigDll = Join-Path $outDir "niro_sig.dll"
$sigObj = Join-Path $buildDir "niro_sig.obj"
$sigRes = Join-Path $buildDir "niro_sig.res"
$sigRc  = Join-Path $srcDir "plugins\sig\niro_sig.rc"
$sigSrc = Join-Path $srcDir "plugins\sig\niro_sig.c"

$batPath = Join-Path $buildDir "build_app.bat"
$bat = @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
rc.exe /nologo /fo "$resFile" "$rcFile"
if errorlevel 1 exit /b 1
rc.exe /nologo /I"$srcDir" /fo "$fbResFile" "$fbRcFile"
if errorlevel 1 exit /b 1
rc.exe /nologo /I"$srcDir" /fo "$sigRes" "$sigRc"
if errorlevel 1 exit /b 1
echo === Compiling niropdf.exe (NiroCore, ZERO MuPDF) ===
cl.exe @"$rspPath"
if errorlevel 1 exit /b 1
link.exe @"$linkRsp"
if errorlevel 1 exit /b 1
echo === Compiling niro_fallback.exe (sandboxed MuPDF worker) ===
cl.exe @"$fbRsp"
if errorlevel 1 exit /b 1
link.exe @"$fbLinkRsp"
if errorlevel 1 exit /b 1
echo === Compiling niro_sig.dll (optional Crypt32 signature plugin) ===
cl.exe /nologo /TC /std:c17 /utf-8 /W4 /wd4996 /MT /O2 /Oi /Gy /GL /GS /guard:cf /DNDEBUG /DWIN64 /DUNICODE /D_UNICODE /I"$srcDir\plugins\sig" /Fo"$sigObj" /c "$sigSrc"
if errorlevel 1 exit /b 1
link.exe /nologo /DLL /LTCG /OPT:REF /OPT:ICF /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /CETCOMPAT /OUT:"$sigDll" "$sigObj" "$sigRes" kernel32.lib crypt32.lib
if errorlevel 1 exit /b 1
echo === DEPENDENTS (niropdf.exe) ===
dumpbin.exe /nologo /dependents "$outExe"
echo === HARDENING (niropdf.exe) ===
dumpbin.exe /nologo /headers "$outExe" | findstr /I "DLL characteristics Guard"
echo === DEPENDENTS (niro_fallback.exe) ===
dumpbin.exe /nologo /dependents "$fbExe"
echo === HARDENING (niro_fallback.exe) ===
dumpbin.exe /nologo /headers "$fbExe" | findstr /I "DLL characteristics Guard"
echo === DEPENDENTS (niro_sig.dll) ===
dumpbin.exe /nologo /dependents "$sigDll"
"@
[System.IO.File]::WriteAllText($batPath, $bat, [System.Text.Encoding]::ASCII)

cmd.exe /c "`"$batPath`""
if ($LASTEXITCODE -ne 0) {
    throw "App build failed (exit $LASTEXITCODE)"
}

$exeMb = [Math]::Round((Get-Item $outExe).Length / 1MB, 2)
$fbMb  = [Math]::Round((Get-Item $fbExe).Length / 1MB, 2)
$sigKb = [Math]::Round((Get-Item $sigDll).Length / 1KB, 1)
Write-Host "=== BUILT $outExe ($exeMb MB) + $fbExe ($fbMb MB) + $sigDll ($sigKb KB) ==="
