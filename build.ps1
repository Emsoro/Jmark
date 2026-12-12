#Requires -Version 5.1
# One-click build: VS2022 (vswhere) + CMake + Ninja.
param(
    [switch]$Debug,
    [switch]$Clean,
    [switch]$Tests,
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

if ($Clean -and (Test-Path $buildDir)) { Remove-Item -Recurse -Force $buildDir }
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

$cmdFile = Join-Path $buildDir "configure_and_build.cmd"
$lines = @(
    "@echo off",
    "call `"$vcvars`" >nul",
    "if errorlevel 1 exit /b 1",
    "cmake -S `"$root`" -B `"$buildDir`" -G Ninja -DCMAKE_BUILD_TYPE=$config -DWERFS_ROOT=`"$WERFS_ROOT`"",
    "if errorlevel 1 exit /b 1",
    "cmake --build `"$buildDir`" --config $config"
)
Set-Content -Path $cmdFile -Value $lines -Encoding Default
Write-Host "Configuring $config build..."
& cmd.exe /d /s /c "`"$cmdFile`""
if ($LASTEXITCODE -ne 0) { throw "Build failed with exit code $LASTEXITCODE" }

$exe = Join-Path $buildDir "Jmark.exe"
Write-Host "Built: $exe"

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
