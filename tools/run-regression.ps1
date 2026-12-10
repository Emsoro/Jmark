#requires -Version 7.0
<#
.SYNOPSIS
Jmark 每个版本的固定回归入口：构建 -> 准备 100MB 混合样例 -> 启动并检查响应。

 Manual checks while the window is open:
  - 状态栏首屏 / 解析 / 帧耗时是否正常（首屏目标 <= 500 ms）
  - 编辑菜单「查找 / 替换 / 标记」(Ctrl+F) 打开面板：查找/替换/标记三个 tab 可切换；普通文本/正则切换；显示「当前/总数」计数与标记数；上一个/下一个按钮；替换/全部替换、标记/取消标记
  - 表格单元格宽高参考 table.png（行高 40px、字号 14px、列宽填满内容区）；悬停出现增删行列按钮；编辑菜单中的行/列命令可操作；插入列后源码光标落在目标单元格并可直接输入
  - 标题栏只保留分屏图标按钮，点击直接进入分屏模式；源码 / 即时模式从视图菜单切换
  - 即时渲染内容栏宽约 A4 并居中留白；点击渲染文字可直接输入、退格、回车并即时重绘
  - 即时模式连续输入中文/普通字符后光标始终停在所输入的行，不再跳到其他行
  - 即时模式点击表格第三行时，光标定位到该数据行对应源码行；输入的文字写入该单元格，不会跑到表格前几行
  - 源码 / 预览右侧滚动条可拖动、点击轨道翻页，分栏模式滚轮双向同步
  - 默认宣纸主题生效；主题循环：宣纸 / 薄荷 / 霓虹蓝 / 晨樱 / 薰衣草 / 奶咖 / 曜石
  - 拖入 .md/.markdown/.txt 文件能打开并切到分屏模式
  - 打开 D:/Work/CPlusPlus/StepDraw/README.md，赞赏章节的 Donate.jpg 能按相对路径渲染
  - ```mermaid 的 graph LR/TB 流程图按 Diagram Design 规范渲染：起止椭圆/步骤圆角矩形/决策菱形、形状承载类型；焦点分支与终点用主题 accent，其余用 muted，节点 ink 描边 1px、6px 圆角、实心三角箭头、纸色标签遮罩；切换主题时配色跟随；非流程图 mermaid 回退为代码块
  - 标题栏与任务栏显示第一版 Jmark 图标；标题栏拖拽与高 DPI 命中
  - 首次启动（无命令行、无草稿）显示 Jmark 欢迎页：标题/副标题/新建·打开·查看示例/最近打开/拖放提示；布局按老版本
  - 欢迎页「新建文档」清空状态、关闭欢迎页并进入分屏编辑界面（空白文档）
  - 欢迎页「查看示例」加载 JmarkSample.md 内容并进入分屏模式
  - 持久化目录 %USERPROFILE%/.jmark（本机 C:/Users/Mason/.jmark）：settings.json / recent.json / draft.json
  - 编辑后 900ms 自动保存：有路径文档写回原文件并清草稿；无路径文档保留本地草稿并在重启时直接恢复；写回失败时才显示恢复提示
  - 关闭窗口不再询问保存：先自动保存有路径文档，再写设置和最近文件
  - 主题/模式切换、打开/保存文件与退出前写设置和最近文件；保存成功后清草稿
  - 左下角显示 Jmark 名称与应用图标；菜单折叠/展开按钮可点击，状态写入 settings.json 的 menuExpanded 并在重启后恢复
  - 目录按钮折叠时位于文档标签同一行；展开时目录占据整个左列并把第一行一起向右挤开，按钮移到目录面板右上角，点击可折叠且不会触发窗口拖拽；图标为外框内竖线（窄=折叠，宽=展开）
#>
param(
    [string]$SamplePath = (Join-Path $PSScriptRoot '../build/release/perf100mb.md'),
    [int]$WaitSeconds = 4
)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$build = Join-Path $root 'build.ps1'
$generator = Join-Path $PSScriptRoot 'generate-regression-md.ps1'
$exe = Join-Path $root 'build/release/Jmark.exe'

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
