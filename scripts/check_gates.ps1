param(
    [string]$BinDir = "build",
    [string]$BenchLog = "",
    [double]$MaxExeMb = 1.65,
    [double]$MaxIdlePrivMb = 2.95,
    [double]$MaxPostSearchPrivMb = 3.15
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$bdir = if ([System.IO.Path]::IsPathRooted($BinDir)) { $BinDir } else { Join-Path $root $BinDir }
$mainExe = Join-Path $bdir "niropdf.exe"
$fbExe   = Join-Path $bdir "niro_fallback.exe"
$sigDll  = Join-Path $bdir "niro_sig.dll"

if (-not (Test-Path $mainExe)) { throw "Missing $mainExe" }
if (-not (Test-Path $fbExe))   { throw "Missing $fbExe" }
if (-not (Test-Path $sigDll))  { throw "Missing $sigDll" }

function Find-DumpBin {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $inst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($inst) {
            $found = Get-ChildItem -Path (Join-Path ($inst | Select-Object -First 1).Trim() "VC\Tools\MSVC") -Recurse -Filter "dumpbin.exe" -ErrorAction SilentlyContinue |
                Where-Object { $_.FullName -match "Hostx64\\x64\\dumpbin\.exe$" } | Select-Object -First 1
            if ($found) { return $found.FullName }
        }
    }
    $cmd = Get-Command dumpbin.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw "dumpbin.exe not found"
}

function Get-DllImports([string]$DumpBin, [string]$Path) {
    $out = & $DumpBin /nologo /dependents $Path
    $dlls = @()
    foreach ($line in $out) {
        if ($line -match '^\s+([A-Za-z0-9_.\-]+\.dll)\s*$') {
            $dlls += $matches[1].ToUpperInvariant()
        }
    }
    return ($dlls | Sort-Object -Unique)
}

$dumpbin = Find-DumpBin
$failed = 0

# Gate 1: niropdf.exe size <= 1.65 MB
$exeMb = (Get-Item $mainExe).Length / 1MB
if ($exeMb -gt $MaxExeMb) {
    Write-Host "[FAIL] niropdf.exe size $([Math]::Round($exeMb, 2)) MB > $MaxExeMb MB"
    $failed++
} else {
    Write-Host "[PASS] niropdf.exe size $([Math]::Round($exeMb, 2)) MB <= $MaxExeMb MB"
}

# Gate 2: exact 7 static DLLs on niropdf.exe (no CRYPT32 / no MuPDF leak!)
$expectedMain = @("ADVAPI32.DLL","COMCTL32.DLL","COMDLG32.DLL","GDI32.DLL","KERNEL32.DLL","SHELL32.DLL","USER32.DLL") | Sort-Object
$actualMain = Get-DllImports $dumpbin $mainExe
if (($actualMain -join ",") -ne ($expectedMain -join ",")) {
    Write-Host "[FAIL] niropdf.exe DLLs mismatch: $($actualMain -join ', ')"
    $failed++
} else {
    Write-Host "[PASS] niropdf.exe has exact 7 native DLLs"
}

# Gate 3: exact 2 static DLLs on niro_fallback.exe
$expectedFb = @("ADVAPI32.DLL","KERNEL32.DLL") | Sort-Object
$actualFb = Get-DllImports $dumpbin $fbExe
if (($actualFb -join ",") -ne ($expectedFb -join ",")) {
    Write-Host "[FAIL] niro_fallback.exe DLLs mismatch: $($actualFb -join ', ')"
    $failed++
} else {
    Write-Host "[PASS] niro_fallback.exe has exact 2 native DLLs"
}

# Gate 4: niro_sig.dll present & tiny (< 512 KB)
$sigKb = (Get-Item $sigDll).Length / 1KB
if ($sigKb -gt 512) {
    Write-Host "[FAIL] niro_sig.dll size $([Math]::Round($sigKb, 1)) KB > 512 KB"
    $failed++
} else {
    Write-Host "[PASS] niro_sig.dll plugin size $([Math]::Round($sigKb, 1)) KB <= 512 KB"
}

# Gate 5: optional benchmark log RAM gates
if ($BenchLog -and (Test-Path $BenchLog)) {
    $txt = Get-Content $BenchLog -Raw
    if ($txt -notmatch "nirocore=1") {
        Write-Host "[FAIL] benchmark did not use NiroCore"
        $failed++
    } else {
        Write-Host "[PASS] benchmark used NiroCore (0 MB MuPDF)"
    }
    if ($txt -match "Idle RAM \(trimmed\):.*Private\s+([0-9.]+)\s+MB") {
        $idlePriv = [double]$matches[1]
        if ($idlePriv -gt $MaxIdlePrivMb) {
            Write-Host "[FAIL] Idle Private RAM $idlePriv MB > $MaxIdlePrivMb MB"
            $failed++
        } else {
            Write-Host "[PASS] Idle Private RAM $idlePriv MB <= $MaxIdlePrivMb MB"
        }
    }
    if ($txt -match "TOTAL After Search:.*Private\s+([0-9.]+)\s+MB") {
        $postPriv = [double]$matches[1]
        if ($postPriv -gt $MaxPostSearchPrivMb) {
            Write-Host "[FAIL] Post-search Private RAM $postPriv MB > $MaxPostSearchPrivMb MB"
            $failed++
        } else {
            Write-Host "[PASS] Post-search Private RAM $postPriv MB <= $MaxPostSearchPrivMb MB"
        }
    }
}

if ($failed -gt 0) { throw "CI gates FAILED ($failed failures)" }
Write-Host "=== ALL v4.0 GATES PASSED ==="
