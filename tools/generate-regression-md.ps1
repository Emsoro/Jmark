#requires -Version 7.0
<#
.SYNOPSIS
生成 JmarkRimix 每个版本都要回归的 100 MB Markdown 压力样例。

样例覆盖：多级标题、setext 标题、长行、行内标记、列表/任务列表、引用、
分隔线、三种语言的代码围栏、带对齐的表格、单行与多行块公式、中英混排、
以及 CRLF/LF 混合换行。文件较大，默认只生成到 build/release 下。
#>
param(
    [string]$OutputPath = (Join-Path $PSScriptRoot '../build/release/perf100mb.md'),
    [double]$TargetMB = 100
)

$ErrorActionPreference = 'Stop'

function New-RegressionChunk {
    param([int]$Index)

    $long = ('中文/English/mixed 段落 with **bold**, *italic*, `inline`, [link](https://example.com/a/b) and $x^2 + y^2 = z^2$. ' * 24)
    $sb = [System.Text.StringBuilder]::new()
    $null = $sb.AppendLine(('# 回归章节 {0} — 混合排版压力样本' -f $Index))
    $null = $sb.AppendLine()
    $null = $sb.AppendLine(('普通段落 #{0}：这是 **加粗**、*斜体*、`行内代码`、[链接](https://example.com/{0}) 与行内公式 $E = mc^2$ 的混合文本。' -f $Index))
    $null = $sb.AppendLine('这一段后面跟随 setext 标题标记，用于验证段落转标题。')
    $null = $sb.AppendLine('==================================================')
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('## 列表与任务')
    $null = $sb.AppendLine('- 无序项 A')
    $null = $sb.AppendLine('  - 嵌套项 A.1')
    $null = $sb.AppendLine('  - 嵌套项 A.2')
    $null = $sb.AppendLine('- 无序项 B')
    $null = $sb.AppendLine('1. 有序项一')
    $null = $sb.AppendLine('2. 有序项二')
    $null = $sb.AppendLine('- [x] 已完成的任务')
    $null = $sb.AppendLine('- [ ] 未完成的任务')
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('> 引用块第一行，包含 `code` 与 **强调**。')
    $null = $sb.AppendLine('> 引用块第二行，用于检查续行高度。')
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('---')
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('### C++ 代码围栏')
    $null = $sb.AppendLine('```cpp')
    $null = $sb.AppendLine('#include <vector>')
    $null = $sb.AppendLine('int main() { // 注释')
    $null = $sb.AppendLine('    std::vector<int> v{1, 2, 3};')
    $null = $sb.AppendLine('    for (auto n : v) { /* 块注释 */ }')
    $null = $sb.AppendLine('    return 0;')
    $null = $sb.AppendLine('}')
    $null = $sb.AppendLine('```')
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('### Python 代码围栏')
    $null = $sb.AppendLine('```python')
    $null = $sb.AppendLine('def add(a, b):')
    $null = $sb.AppendLine('    """docstring with 中文"""')
    $null = $sb.AppendLine('    return a + b  # 行注释')
    $null = $sb.AppendLine('```')
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('### JSON 代码围栏')
    $null = $sb.AppendLine('```json')
    $null = $sb.AppendLine('{"id": 1, "ok": true, "name": "回归测试"}')
    $null = $sb.AppendLine('```')
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('### 带对齐的表格')
    $null = $sb.AppendLine('| 名称 | 数值 | 对齐 |')
    $null = $sb.AppendLine('|:-----|-----:|:----:|')
    $null = $sb.AppendLine('| alpha | 123 | 居中 |')
    $null = $sb.AppendLine(('| beta-{0} | 456 | 右对齐 |' -f $Index))
    $null = $sb.AppendLine('| 中文项 | 789 | 左对齐 |')
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('### 多行块公式')
    $null = $sb.AppendLine('$$')
    $null = $sb.AppendLine('\begin{aligned}')
    $null = $sb.AppendLine('a &= b + c \\')
    $null = $sb.AppendLine('d &= e - f')
    $null = $sb.AppendLine('\end{aligned}')
    $null = $sb.AppendLine('$$')
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('### 超长单行')
    $null = $sb.AppendLine($long)
    $null = $sb.AppendLine()
    $null = $sb.AppendLine('---')
    return $sb.ToString()
}

$full = [System.IO.Path]::GetFullPath($OutputPath)
$dir = Split-Path -Parent $full
if (-not (Test-Path -LiteralPath $dir)) {
    New-Item -ItemType Directory -Path $dir | Out-Null
}

$targetBytes = [long][math]::Round($TargetMB * 1MB)
$utf8NoBom = [System.Text.UTF8Encoding]::new($false)
$writer = [System.IO.StreamWriter]::new($full, $false, $utf8NoBom)
try {
    $index = 1
    while ($writer.BaseStream.Length -lt $targetBytes) {
        $chunk = New-RegressionChunk $index
        # 奇数段使用 LF，偶数段保留 CRLF，覆盖 EOL 归一化路径。
        if (($index % 2) -eq 1) {
            $chunk = $chunk.Replace("`r`n", "`n")
        }
        $writer.Write($chunk)
        if (($index % 25) -eq 0) { $writer.Flush() }
        $index++
    }
} finally {
    $writer.Dispose()
}

$size = (Get-Item -LiteralPath $full).Length
'Generated: {0} ({1:N1} MB)' -f $full, ($size / 1MB)
