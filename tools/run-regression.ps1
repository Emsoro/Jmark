#requires -Version 7.0
<#
.SYNOPSIS
JmarkRimix 每个版本的固定回归入口：构建 -> 准备 100MB 混合样例 -> 启动并检查响应。

 Manual checks while the window is open:
  - 状态栏首屏 / 解析 / 帧耗时是否正常（首屏目标 <= 500 ms）
  - Ctrl+F 查找、F3/Shift+F3 命中导航
  - 表格单元格宽高参考 table.png（行高 40px、字号 14px、列宽填满内容区）；悬停出现增删行列按钮；编辑菜单中的行/列命令可操作；插入列后源码光标落在目标单元格并可直接输入
  - 标题栏「即时 / 分屏」图标文字按钮可切换模式，再点返回源码
  - 即时渲染内容栏宽约 A4 并居中留白；点击渲染文字可直接输入、退格、回车并即时重绘
  - 源码 / 预览右侧滚动条可拖动、点击轨道翻页，分栏模式滚轮双向同步
  - 默认宣纸主题生效；主题循环：宣纸 / 护眼 / 霓虹蓝 / 晨樱 / 薰衣草 / 奶咖 / 暗色
  - 拖入 .md/.markdown/.txt 文件能打开并切到分屏模式
  - 打开 D:/Work/CPlusPlus/StepDraw/README.md，赞赏章节的 Donate.jpg 能按相对路径渲染
  - 标题栏与任务栏显示第一版 Jmark 图标；标题栏拖拽与高 DPI 命中
#>
param(
    [string]$SamplePath = (Join-Path $PSScriptRoot '../build/release/perf100mb.md'),
    [int]$WaitSeconds = 4
)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$build = Join-Path $root 'build.ps1'
$generator = Join-Path $PSScriptRoot 'generate-regression-md.ps1'
$exe = Join-Path $root 'build/release/JmarkRimix.exe'

'== Build =='
& $build
if ($LASTEXITCODE -ne 0) { throw "构建失败，退出码 $LASTEXITCODE" }

$fullSample = [System.IO.Path]::GetFullPath($SamplePath)
if (-not (Test-Path -LiteralPath $fullSample)) {
    '== Generate regression sample =='
    & $generator -OutputPath $fullSample
}

if (-not (Test-Path -LiteralPath $exe)) { throw "找不到可执行文件: $exe" }

'== Launch with regression sample =='
$p = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $fullSample) -PassThru
try {
    Start-Sleep -Seconds $WaitSeconds
    $p.Refresh()
    if ($p.HasExited) { throw "应用在 $WaitSeconds 秒内退出，退出码 $($p.ExitCode)" }
    if (-not $p.Responding) { throw '应用窗口无响应' }
    'PASS: 100MB 混合样例打开后应用保持响应。'
    '请按脚注清单完成人工交互检查后关闭窗口。'
} finally {
    if (-not $p.HasExited) {
        $p.CloseMainWindow() | Out-Null
        Start-Sleep -Seconds 2
        $p.Refresh()
        if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
    }
}
