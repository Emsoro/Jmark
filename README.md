# Jmark

**原生 Markdown 编辑器** —— Windows 10/11 x64，C++20 + Direct2D/DirectWrite 全自绘界面，单 exe、无需 WebView/JS 运行时。

当前版本：**2.1.0** · 许可证：MIT

## 特性

**三种视图模式**

- 源码模式：等宽字体 + 语法着色，逐字光标定位、选区、软换行（中英文混排、标点不落行首）
- 分屏模式：左侧源码右侧预览，滚动联动
- 即时模式：所见即所得的渲染编辑

**Markdown 渲染**

- 标题、段落、有序/无序/任务列表、引用、分隔线
- 围栏代码块 + 语法高亮，行内代码
- 表格渲染，并支持可视化增删行列（表格菜单 / 悬浮按钮）
- 行内公式与块公式、Mermaid 图表（含暗色皮肤）、本地图片

**编辑**

- 中文输入法完整支持：组字预览会占位把后随文字推开，候选窗跟随光标
- 撤销/重做，查找/替换（支持正则、命中标记）
- 右键插入菜单（标题、链接、图片等）
- 编辑内容自动保存到原文件；支持拖拽 md 文件到窗口打开

**界面**

- Obsidian 风格标签页：选中标签底部外翻、悬停显示关闭、宽度自适应收窄、右键关闭其他/右侧
- 目录树只列出目录与 markdown 文档，另有标题大纲与跳转
- 标题栏、状态栏全部自绘；状态栏显示模式、行/列/字符/块数与解析耗时
- 7 套主题：宣纸、薄荷、霓虹蓝、晨樱、薰衣草、奶咖、曜石（Dracula）
- 新建文档时在同目录生成 md 文件与同级 `assets` 图片目录
- 启动恢复上次窗口位置、尺寸、标签与视图模式

## 快捷键

| 快捷键 | 功能 |
| --- | --- |
| `Ctrl+N` / `Ctrl+O` | 新建 / 打开 |
| `Ctrl+S` / `Ctrl+Shift+S` | 保存 / 另存为 |
| `Ctrl+Z` / `Ctrl+Y` | 撤销 / 重做 |
| `Ctrl+A` / `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | 全选 / 复制 / 剪切 / 粘贴 |
| `Ctrl+F` | 查找替换 |
| `F3` / `Shift+F3` | 下一个 / 上一个匹配 |

## 构建

依赖：

- Windows 10/11 x64 与 Visual Studio 2022（Desktop development with C++）
- CMake ≥ 3.25、Ninja
- Werfs 框架源码，默认从同级目录 `..\Werfs` 读取（框架自带 lunasvg/plutovg 依赖）

一键构建：

```powershell
.\build.ps1                 # Release
.\build.ps1 -Debug          # Debug
.\build.ps1 -Clean          # 清理后重建
.\build.ps1 -WERFS_ROOT D:\Cplusplus\Werfs
```

产物：`build\release\Jmark.exe`（版本号写入 exe 的 VERSIONINFO，可在文件属性查看）。

等价的手动命令：

```powershell
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DWERFS_ROOT=../Werfs
cmake --build build/release
```

## 目录结构

```
src/
  main.cpp          程序入口、命令与菜单绑定、窗口装配
  app/              设置持久化（主题、模式、窗口框架、标签）
  host/             Win32 宿主窗口、输入/IME 分发、渲染目标
  md/               Markdown 解析、布局、高亮、表格、公式、Mermaid、文本缓冲
  ui/               自绘控件（标签栏、源码编辑器、预览、目录树、状态栏等）
  resources/        图标与位图资源
tools/              回归样例生成与脚本
CODE_PLAN.md        实施计划、设计与回归基线
```

## 版本

- `2.1.0` — 大文件性能与正确性修复：编辑只重建受影响分块并共享其余分块，插入行即时参与解析；切换标签/自动保存共享快照、不再复制全文；查找改为分块流式扫描；保存改为临时文件 + 原子替换并真实反馈失败；查找偏移随编辑/撤销同步；大纲条目点击跳转、标签悬停高亮离开即清除
- `2.0.0` — 标签页、主题、窗口记忆与编辑器排版/输入法定位修复
- `1.0.x` — 首个可用版本系列

## 交流

扫码进群，反馈问题或提建议：

<img src="contact.png" alt="扫码进群" width="240">

