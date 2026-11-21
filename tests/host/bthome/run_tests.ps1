# Regenerate the vectors and build + run the BtHomeParser host test.
#
#   powershell -ExecutionPolicy Bypass -File tests\bthome\run_tests.ps1
#
# Uses MSVC when available (looked up via vswhere), otherwise falls back to g++/clang++
# on PATH. The parser needs no ESPHome or ESP-IDF headers: tests/host/stubs provides
# a no-op esphome/core/log.h and a self-contained AES-128-CCM for mbedtls/ccm.h.

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$out = Join-Path $here "test_bthome_sbdw.exe"

Write-Host "== generating vectors =="
python (Join-Path $here "gen_vectors.py")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$src = Join-Path $here "test_bthome_sbdw.cpp"
$stubs = Join-Path $here "..\stubs"

function Find-VcVars {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { return $null }
    # -prerelease so VS Insiders/preview installs are found too.
    $roots = & $vswhere -latest -prerelease -products * -property installationPath 2>$null
    foreach ($root in $roots) {
        $bat = Join-Path $root "VC\Auxiliary\Build\vcvars64.bat"
        if (Test-Path $bat) { return $bat }
    }
    return $null
}

Write-Host "== building =="
$vcvars = Find-VcVars
if ($vcvars) {
    $obj = Join-Path $here "obj\"
    New-Item -ItemType Directory -Force -Path $obj | Out-Null
    $cmd = "call `"$vcvars`" >nul && cl /nologo /EHsc /W4 /std:c++17 /I `"$stubs`" /Fo`"$obj`" /Fe`"$out`" `"$src`""
    cmd /c $cmd
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} else {
    $cxx = $null
    foreach ($c in @("g++", "clang++")) {
        if (Get-Command $c -ErrorAction SilentlyContinue) { $cxx = $c; break }
    }
    if (-not $cxx) { throw "no C++ compiler found (need MSVC, g++ or clang++)" }
    & $cxx -std=c++17 -Wall -Wextra -I $stubs -o $out $src
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "== running =="
& $out
exit $LASTEXITCODE
