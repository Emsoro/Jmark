#Requires -Version 5.1
# One-click build: VS2022 (vswhere) + CMake + Ninja + ccache.
# ccache is picked up automatically when present (winget install Ccache.Ccache);
# pass -NoCcache to build without it.
param(
    [switch]$Debug,
    [switch]$Clean,
    [switch]$Tests,
    [switch]$SpecReport,
    [switch]$VscodeComparison,
    [switch]$NoCcache,
    [string]$CcacheDir = "",
    [string]$WERFS_ROOT = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not $WERFS_ROOT) { $WERFS_ROOT = "..\Werfs" }
if (-not [System.IO.Path]::IsPathRooted($WERFS_ROOT)) { $WERFS_ROOT = Join-Path $root $WERFS_ROOT }
$resolvedWerfs = Resolve-Path -LiteralPath $WERFS_ROOT -ErrorAction SilentlyContinue
if (-not $resolvedWerfs) { throw "Werfs directory not found: $WERFS_ROOT" }
$WERFS_ROOT = $resolvedWerfs.Path
if (-not (Test-Path (Join-Path $WERFS_ROOT "framework\src\core\Core.h"))) { throw "Not a Werfs root: $WERFS_ROOT" }

$config = if ($Debug) { "Debug" } else { "Release" }
$buildDir = Join-Path $root "build\$($config.ToLowerInvariant())"

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found; install VS2022 Desktop C++ workload." }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "VS2022 C++ toolchain not found." }
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found: $vcvars" }

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) { throw "cmake not found on PATH." }

# --- ccache ----------------------------------------------------------------
# Compiler cache lives outside build\<config> so -Clean (which wipes the build
# tree) does not throw away cached objects.
$ccache = $null
if (-not $NoCcache) {
    $cc = Get-Command ccache -ErrorAction SilentlyContinue
    if ($cc) {
        $ccache = $cc.Source
    } else {
        $candidates = @(
            (Join-Path $env:LOCALAPPDATA "Microsoft\WinGet\Links\ccache.exe"),
            (Join-Path $env:ProgramFiles "ccache\ccache.exe"),
            (Join-Path $env:USERPROFILE "scoop\shims\ccache.exe")
        )
        foreach ($candidate in $candidates) {
            if (Test-Path -LiteralPath $candidate) { $ccache = $candidate; break }
        }
    }
    if ($ccache) {
        if (-not $CcacheDir) {
            $CcacheDir = if ($env:CCACHE_DIR) { $env:CCACHE_DIR } else { Join-Path $root ".ccache" }
        }
        New-Item -ItemType Directory -Force -Path $CcacheDir | Out-Null
        $env:CCACHE_DIR = $CcacheDir
        if (-not $env:CCACHE_MAXSIZE) { $env:CCACHE_MAXSIZE = "5G" }
    } else {
        Write-Warning "ccache not found (install: winget install Ccache.Ccache); building without compiler cache."
    }
}

if ($Clean -and (Test-Path $buildDir)) { Remove-Item -Recurse -Force $buildDir }
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

# Skip the CMake configure step on incremental builds when nothing that affects
# the generated Ninja files changed. Edits to CMakeLists.txt or added/removed
# sources are still detected by Ninja itself (CMake re-runs on its own).
$ccacheArg = if ($ccache) { $ccache.Replace('\', '/') } else { "" }
$signature = "$config|$WERFS_ROOT|$cmake|$ccacheArg"
$stampFile = Join-Path $buildDir "configure.stamp"
$needConfigure = $true
if ((Test-Path (Join-Path $buildDir "build.ninja")) -and (Test-Path $stampFile)) {
    $prev = (Get-Content -LiteralPath $stampFile -Raw).Trim()
    $needConfigure = ($prev -ne $signature)
}

$lines = @(
    "@echo off",
    "call `"$vcvars`" >nul",
    "if errorlevel 1 exit /b 1"
)
if ($needConfigure) {
    $lines += "cmake -S `"$root`" -B `"$buildDir`" -G Ninja -DCMAKE_BUILD_TYPE=$config -DWERFS_ROOT=`"$WERFS_ROOT`" -DCMAKE_C_COMPILER_LAUNCHER=`"$ccacheArg`" -DCMAKE_CXX_COMPILER_LAUNCHER=`"$ccacheArg`""
    $lines += "if errorlevel 1 exit /b 1"
}
$lines += "cmake --build `"$buildDir`" --config $config"

$cmdFile = Join-Path $buildDir "configure_and_build.cmd"
Set-Content -Path $cmdFile -Value $lines -Encoding Default
if ($needConfigure) { Write-Host "Configuring $config build..." } else { Write-Host "Building $config (configure up to date)..." }
if ($ccache) { Write-Host "ccache: $ccache  (cache: $CcacheDir)" } else { Write-Host "ccache: disabled" }
& cmd.exe /d /s /c "`"$cmdFile`""
if ($LASTEXITCODE -ne 0) { throw "Build failed with exit code $LASTEXITCODE" }
Set-Content -Path $stampFile -Value $signature -Encoding Default

$exe = Join-Path $buildDir "Jmark.exe"
Write-Host "Built: $exe"

if ($ccache) {
    Write-Host "ccache stats:"
    & $ccache --show-stats
}

# -Tests also runs the headless suite: document kernel, widget interactions and a
# markdown render pass. It needs no window and no input device, so it is CI-safe.
if ($Tests) {
    $testExe = Join-Path $buildDir "JmarkTests.exe"
    if (-not (Test-Path $testExe)) { throw "Test binary missing: $testExe" }
    Write-Host "Running $testExe"
    & $testExe
    if ($LASTEXITCODE -ne 0) { throw "Tests failed with exit code $LASTEXITCODE" }
    Write-Host "Tests passed"
}

# -SpecReport runs the downloaded CommonMark/GFM fixtures through JmarkSpecProbe
# and writes a text-level agreement report. It needs Python on PATH.
if ($SpecReport) {
    $probe = Join-Path $buildDir "JmarkSpecProbe.exe"
    if (-not (Test-Path $probe)) { throw "Spec probe missing: $probe" }
    $report = Join-Path $buildDir "spec-report.md"
    Write-Host "Generating $report"
    & python (Join-Path $root "tools\spec_report.py") --probe $probe --out $report
    if ($LASTEXITCODE -ne 0) { throw "Spec report failed with exit code $LASTEXITCODE" }
}

# -VscodeComparison compares Jmark with a markdown-it baseline configured the
# way VSCode's built-in preview uses it. It needs Python, Node.js and the local
# node_modules under tools/vscode-compare.
if ($VscodeComparison) {
    $probe = Join-Path $buildDir "JmarkSpecProbe.exe"
    if (-not (Test-Path $probe)) { throw "Spec probe missing: $probe" }
    $report = Join-Path $buildDir "vscode-comparison.md"
    Write-Host "Generating $report"
    & python (Join-Path $root "tools\vscode_compare.py") --probe $probe --out $report
    if ($LASTEXITCODE -ne 0) { throw "VSCode comparison failed with exit code $LASTEXITCODE" }
}
