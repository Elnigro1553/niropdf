param(
    [string]$ReleaseExe = "build\niropdf.exe"
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$muDir = Join-Path $root "thirdparty\mupdf-1.28.7-source"
$srcDir = Join-Path $root "src"
$buildDir = Join-Path $root "build"
$objDir = Join-Path $buildDir "obj_asan"
$asanExe = Join-Path $buildDir "niropdf_asan.exe"
$relExe = if ([System.IO.Path]::IsPathRooted($ReleaseExe)) { $ReleaseExe } else { Join-Path $root $ReleaseExe }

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
    throw "No se encontro vcvars64.bat."
}

$vcvars = Find-VcVars64
New-Item -ItemType Directory -Path $objDir -Force | Out-Null
Remove-Item "$objDir\*.obj" -Force -ErrorAction SilentlyContinue

$cFiles = Get-ChildItem $srcDir -Recurse -Filter "*.c" |
    Where-Object { $_.Name -ne "fallback_worker.c" -and $_.Name -ne "niro_sig.c" } |
    Sort-Object FullName | ForEach-Object { "`"$($_.FullName)`"" }

$rspPath = Join-Path $buildDir "asan.rsp"
$lines = @(
    "/nologo",
    "/TC", "/std:c17", "/utf-8", "/W4", "/wd4996", "/wd4200", "/wd4100",
    "/MT", "/Od", "/Zi", "/fsanitize=address", "/MP",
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
    "/Fd`"$objDir\asan.pdb`"",
    "/c"
) + $cFiles
[System.IO.File]::WriteAllLines($rspPath, $lines, [System.Text.Encoding]::ASCII)

$resFile = Join-Path $buildDir "app_asan.res"
$rcFile = Join-Path $srcDir "app.rc"
$linkRsp = Join-Path $buildDir "asan_link.rsp"
$linkLines = @(
    "/nologo",
    "/SUBSYSTEM:WINDOWS",
    "/ENTRY:wWinMainCRTStartup",
    "/DEBUG",
    "/OUT:`"$asanExe`"",
    "`"$objDir\*.obj`"",
    "`"$resFile`"",
    "`"$buildDir\libnirocore_deps.lib`"",
    "kernel32.lib", "user32.lib", "gdi32.lib", "comdlg32.lib", "comctl32.lib",
    "shell32.lib", "advapi32.lib", "psapi.lib"
)
[System.IO.File]::WriteAllLines($linkRsp, $linkLines, [System.Text.Encoding]::ASCII)

$batPath = Join-Path $buildDir "build_asan.bat"
$bat = @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
rc.exe /nologo /fo "$resFile" "$rcFile"
if errorlevel 1 exit /b 1
cl.exe @"$rspPath"
if errorlevel 1 exit /b 1
link.exe @"$linkRsp"
if errorlevel 1 exit /b 1
"@
[System.IO.File]::WriteAllText($batPath, $bat, [System.Text.Encoding]::ASCII)

Write-Host "=== Building AddressSanitizer test binary (NiroCore) ==="
cmd.exe /c "`"$batPath`""
if ($LASTEXITCODE -ne 0) {
    throw "ASAN build failed (exit $LASTEXITCODE)"
}

$sigDllSrc = Join-Path $buildDir "niro_sig.dll"
$sigDllDst = Join-Path $buildDir "niro_sig_asan_copy.dll"
if (Test-Path $sigDllSrc) { Copy-Item $sigDllSrc $sigDllDst -Force }
# ASAN exe sits in build\, so it automatically loads build\niro_sig.dll during dynamic test
Write-Host "=== Running ASAN --selftest ==="
$asanOut = Join-Path $buildDir "asan_selftest.txt"
$asanRunBat = Join-Path $buildDir "run_asan.bat"
$runBat = @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
"$asanExe" --selftest > "$asanOut" 2>&1
exit /b %ERRORLEVEL%
"@
[System.IO.File]::WriteAllText($asanRunBat, $runBat, [System.Text.Encoding]::ASCII)
cmd.exe /c "`"$asanRunBat`""
$asanExit = $LASTEXITCODE
if (Test-Path $asanOut) {
    Get-Content $asanOut
    Remove-Item $asanOut -Force -ErrorAction SilentlyContinue
}
if ($asanExit -ne 0) {
    throw "ASAN selftest FAILED (exit $asanExit)"
}

if (Test-Path $relExe) {
    Write-Host "=== Running Release --selftest ($relExe) ==="
    $tmpOut = Join-Path $env:TEMP "niro_selftest_rel.txt"
    $p = Start-Process -FilePath $relExe -ArgumentList "--selftest" -Wait -PassThru -RedirectStandardOutput $tmpOut
    if (Test-Path $tmpOut) {
        Get-Content $tmpOut
        Remove-Item $tmpOut -Force -ErrorAction SilentlyContinue
    }
    if ($p.ExitCode -ne 0) {
        throw "Release selftest FAILED (exit $($p.ExitCode))"
    }
}

# Clean ASAN temporary artifacts
Remove-Item $sigDllDst, $asanExe, $objDir, $rspPath, $linkRsp, $batPath, $asanRunBat, $resFile -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item (Join-Path $buildDir "niropdf_asan.ilk"), (Join-Path $buildDir "niropdf_asan.pdb") -Force -ErrorAction SilentlyContinue
Write-Host "=== ALL SELF-TESTS PASSED (ASAN + RELEASE) ==="
