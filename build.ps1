param(
    [string]$Config = "Release",
    [string]$Arch = "x64",
    [switch]$Clean,
    [switch]$DevMode,   # 不嵌入前端资源：构建后把 frontend 复制到 exe 旁，改 UI 只需重新启动
    [string]$TauriCppDir = "D:/Cplusplus/TauriCPP"
)

$ErrorActionPreference = "Stop"
$ProjectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $ProjectDir "build"

# ---------------------------------------------------------------------------
# 定位 Visual Studio 2022（优先 vswhere，其次常见安装目录）
# ---------------------------------------------------------------------------
function Find-VS2022 {
    $programFilesX86 = [Environment]::GetFolderPath("ProgramFilesX86")
    if (-not $programFilesX86) { $programFilesX86 = "C:\Program Files (x86)" }
    $vswhere = Join-Path $programFilesX86 "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $found = & $vswhere -latest -products * `
            -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
            -property installationPath 2>$null
        if ($found) { $found = ($found | Select-Object -First 1).Trim() }
        if ($found -and (Test-Path (Join-Path $found "VC\Auxiliary\Build\vcvarsall.bat"))) {
            return $found
        }
    }
    $programFiles = [Environment]::GetFolderPath("ProgramFiles")
    if (-not $programFiles) { $programFiles = "C:\Program Files" }
    foreach ($root in @($programFiles, $programFilesX86)) {
        if (-not $root) { continue }
        foreach ($edition in @("Enterprise", "Professional", "Community", "BuildTools")) {
            $candidate = Join-Path $root "Microsoft Visual Studio\2022\$edition"
            if (Test-Path (Join-Path $candidate "VC\Auxiliary\Build\vcvarsall.bat")) {
                return $candidate
            }
        }
    }
    return $null
}

$vsPath = Find-VS2022
if (-not $vsPath) {
    Write-Error "未找到 Visual Studio 2022（需要“使用 C++ 的桌面开发”工作负载）。"
    exit 1
}
$vcvarsall = Join-Path $vsPath "VC\Auxiliary\Build\vcvarsall.bat"

# ---------------------------------------------------------------------------
# 定位 CMake（VS 自带一份；PATH 上没有也能构建）
# ---------------------------------------------------------------------------
function Find-CMake {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $programFiles = [Environment]::GetFolderPath("ProgramFiles")
    if (-not $programFiles) { $programFiles = "C:\Program Files" }
    $programFilesX86 = [Environment]::GetFolderPath("ProgramFilesX86")
    if (-not $programFilesX86) { $programFilesX86 = "C:\Program Files (x86)" }
    $candidates = @(
        (Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"),
        (Join-Path $programFiles "CMake\bin\cmake.exe"),
        (Join-Path $programFilesX86 "CMake\bin\cmake.exe")
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path $c)) { return $c }
    }
    return $null
}

$cmake = Find-CMake
if (-not $cmake) {
    Write-Error "未找到 cmake.exe，请安装 CMake 或修复 Visual Studio 的 CMake 组件。"
    exit 1
}

if ($Clean -and (Test-Path $BuildDir)) {
    Write-Host "清理 build 目录…" -ForegroundColor Yellow
    Remove-Item -Recurse -Force $BuildDir
}

Write-Host "Visual Studio : $vsPath" -ForegroundColor DarkGray
Write-Host "CMake         : $cmake" -ForegroundColor DarkGray
Write-Host "TauriCPP      : $TauriCppDir" -ForegroundColor DarkGray

$cmakeArgs = @(
    "-G", "Visual Studio 17 2022",
    "-A", $Arch,
    "-B", $BuildDir,
    "-S", $ProjectDir,
    "-DTAURICPP_DIR=$TauriCppDir"
)
if ($DevMode) {
    $cmakeArgs += "-DEMBED_FRONTEND=OFF"
    Write-Host "开发模式：前端从 exe 同级 frontend 目录加载（改 UI 无需重新编译）" -ForegroundColor Yellow
}

Write-Host "配置：Visual Studio 17 2022 / $Arch / $Config" -ForegroundColor Cyan

# vcvarsall 用于提供 cl.exe 所在环境；随后调用绝对路径的 cmake，避免依赖 PATH。
# 通过临时 cmd 脚本执行，避免带空格的参数被 cmd /c 拆分。
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$cfgScript = Join-Path $BuildDir "_configure.cmd"
$cfgLines = @(
    "@echo off",
    "call `"$vcvarsall`" $Arch >nul",
    "if errorlevel 1 exit /b 1",
    "`"$cmake`" $($cmakeArgs | ForEach-Object { if ($_ -match '[\s]') { '"{0}"' -f $_ } else { $_ } })"
)
Set-Content -Path $cfgScript -Value $cfgLines -Encoding ASCII
& $cfgScript
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "编译 $Config …" -ForegroundColor Cyan
& $cmake --build $BuildDir --config $Config
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$outDir = Join-Path $BuildDir $Config
if ($DevMode) {
    $frontendDest = Join-Path $outDir "frontend"
    if (Test-Path $frontendDest) { Remove-Item -Recurse -Force $frontendDest }
    Copy-Item -Recurse -Force (Join-Path $ProjectDir "frontend") $frontendDest
}

$exePath = Join-Path $outDir "Jmark.exe"
if (Test-Path $exePath) {
    $size = (Get-Item $exePath).Length / 1MB
    Write-Host ("构建成功：{0} ({1:N2} MB)" -f $exePath, $size) -ForegroundColor Green
} else {
    Write-Host "构建结束，但未找到 Jmark.exe。" -ForegroundColor Yellow
    exit 1
}
