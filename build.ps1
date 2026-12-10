#Requires -Version 5.1
# One-click build: VS2022 (vswhere) + CMake + Ninja.
param(
    [switch]$Debug,
    [switch]$Clean,
    [string]$WERFS_ROOT = "D:\Work\CPlusPlus\Werfs"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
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

$exe = Join-Path $buildDir "JmarkRimix.exe"
Write-Host "Built: $exe"
