# JmarkRimix 实施计划与技术验证报告

> 版本：0.1.0.0
> 日期：2026-12-10
> 仓库：本地工程 `D:\Work\CPlusPlus\JmarkRimix`（参考项目均**不提交**）
> 技术基线：Windows 10/11 x64 · C++20 · MSVC 19.4x · Werfs 0.14.4.0（WAML + MVVM + Direct2D/DirectWrite）· MIT
> 需求来源：`JmarkRimixRequirement.txt`
> 参考项目：第一版 `Jmark`（Vditor/Lute/WebView2）、`Shazao-markdown.exe`（C++ 参考，无源码）、`velora-0.5.1`、`rumark-0.2.11`、`solomd-5.5.4`（Rust 参考）

---

## 0. 一句话说明

**JmarkRimix = 基于 Werfs 控件/渲染内核的 C++ 原生 Markdown 编辑器**：无 WebView、无 JS、无 ECharts；自绘标题栏 + 源码/即时渲染/分栏三模式 + 公式/表格/嵌套标题/列表/代码高亮，目标为 100 MB Markdown 首屏 ≤ 500 ms、编辑逐键流畅。

---

# 第一部分：需求拆解与现状

## 1. 需求逐条落点

| 编号 | 需求 | 落点 | 状态 |
|---|---|---|---|
| N1 | 基于 Werfs 框架 | `wui::Widget` 树 + `PaintCtx` + D2D/DWrite + `Texture`/Overlay，复用 `framework/src` 全部内核 | ✅ 设计 |
| N2 | 第一步自绘标题栏（同第一版） | 自研 `JmarkHost`：无边框 `WS_POPUP` + `WM_NCCALCSIZE`/`WM_NCHITTEST` + 原生 Aero Snap；`TitleBarWidget` 自绘品牌/文件菜单/窗口按钮 | ✅ 设计 |
| N3 | 不做 ECharts | 完全不引入；Mermaid 流程图以原生 `PaintCtx` 轻量子集渲染（graph LR/TB），样式按 diagram-design-main 语义色 + 主题 Token，不引入 JS 栈 | ✅ 实现 |
| N4 | 公式 | `MathRenderer`：LaTeX 子集 → Unicode/DirectWrite 排版（行内 `$…$` / 块 `$$…$$`） | ✅ 设计 |
| N5 | 表格 + 增删行/列辅助组件 | `TableModel` + 表格悬浮工具条（行上/下插、列左/右插、删行、删列、对齐） | ✅ 设计 |
| N6 | 嵌套标题 / 无序列表 / 标题 | 块解析器 `BlockKind::{Heading,Bullet,Ordered,Task,Quote,Callout}` + `depth` 缩进 | ✅ 设计 |
| N7 | 代码高亮 | `Highlight`：C++/Rust/Python/JS/JSON/SQL 等词法着色（按 span，仅可见区） | ✅ 设计 |
| N8 | 即时渲染 | 每次编辑只重解析脏行、只重排可见区，无 debounce | ✅ 设计 |
| N9 | 分栏模式 | `SourceEditorWidget` + `PreviewWidget` 共享同一 `TextBuffer`，可调分隔条 | ✅ 设计 |
| N10 | 100 MB 首屏 ≤ 500 ms | 分块 TextBuffer + 首屏预算解析 + 行级 Fenwick 虚拟视窗 + 可见区才排版 | ✅ 设计 |
| N11 | 编辑流畅 | 分块增量编辑、逆操作撤销、行高缓存按结构版本失效、绘制期写回命中区域 | ✅ 设计 |

## 2. 参考项目结论（不提交，仅取技术）

| 项目 | 可移植结论 | 不采纳 |
|---|---|---|
| Jmark v1 | 功能清单、三模式语义、标题栏拖拽阈值 4 px、自绘确认框 | WebView2/Vditor/Lute/ECharts/KaTeX/Mermaid 全部 JS 栈 |
| velora | 分块 `TextBuffer`（4 KiB + 换行偏移表 + 前缀索引）、字节跨度投影、首屏 2000 根预算、Fenwick 行高、脏区增量、逆操作撤销、100 MiB 不整体物化 | Rust 运行时/GPUI/tree-sitter 全量语法树 |
| rumark | 纯函数 `rendered_window(strides, scroll, viewport, overdraw, focus_row)`、`VisibleTreeSnapshot` 四个索引、预算分块解析抵消 15.6 ms 定时器粒度 | 同 velora 的 Rust 生态依赖 |
| solomd | 重负载（KaTeX/hljs）首屏后加载、视口优先串行渲染队列、SVG LRU、主题延迟构造 | Vue/CodeMirror/WebView 架构 |

## 3. Werfs 能力核对（实测/读码）

| 能力 | 结论 |
|---|---|
| Win32 窗口 + D2D + DPI + 输入分发 | `samples/shared/SampleHost.*` 可复用/可派生，但**无自绘标题栏**（`WM_NCCALCSIZE`/`WM_NCHITTEST` 均未处理） |
| `PaintCtx` | `FillRect`/`FillRoundRect`/`StrokeRect`/`DrawLine`/`DrawBitmap`/`DrawText`/`PushClip` 等齐全，足够自绘一切 |
| 文本 | `ITextService`/`DWriteTextService` 测量 + `FontWeightToDWrite`；`TextBox` 有光标/选区/剪贴板/IME，但**无富文本 span、无撤销栈** |
| MVVM | `ObservableProperty`/`RelayCommand`/`ObservableList`/`Binding` 齐全 |
| Overlay | `MakeMenuLayer`/`MakeDialogLayer` 等，菜单/确认框可直接用 |
| 第三方 | 仅 lunasvg/plutovg；**无 Markdown/HTML/数学库**，解析器必须自研 |
| 结论 | 复用 Werfs 内核 + 自研 Host（标题栏）+ 自研控件/解析/排版，不改 Werfs 源码 |

---

# 第二部分：目标架构

## 4. 分层

```
┌─────────────────────────────────────────────────────────┐
│ JmarkHost (Win32)  borderless / 自绘标题栏命中 / D2D / 输入 / IME / 帧泵 │
├─────────────────────────────────────────────────────────┤
│ UI 层  RootWidget ─┬─ TitleBarWidget   菜单/窗口按钮/拖拽区      │
│                    ├─ ToolBarWidget    模式/表格/主题/文件       │
│                    ├─ SourceEditorWidget  源码编辑（虚拟行）     │
│                    ├─ PreviewWidget       渲染预览（虚拟块）     │
│                    ├─ SplitterWidget      分栏拖动               │
│                    └─ StatusBarWidget     行列/字数/耗时        │
├─────────────────────────────────────────────────────────┤
│ 文档层 TextBuffer(分块) ─ BlockIndex(行→块) ─ Parser(行扫描 → 块/内联) │
│          ├ Highlight(词法 span) ├ TableModel(行列编辑)            │
│          └ MathRenderer(LaTeX 子集 → 绘制序列)                    │
├─────────────────────────────────────────────────────────┤
│ 布局层 RowFenwick(行高前缀和) + rendered_window(纯函数) + 块布局缓存 │
├─────────────────────────────────────────────────────────┤
│ Werfs 内核  wui::Widget / PaintCtx / D2D / DWrite / Overlay / MVVM │
└─────────────────────────────────────────────────────────┘
```

## 5. 数据流（单一事实来源）

```
磁盘 UTF-8 ──▶ TextBuffer（LF 归一 + BOM 剥离 + 4 KiB 分块）
                 │  edit(off, remove, insert) → 仅重建受影响 chunk
                 ▼
             行索引（每 chunk 换行偏移 + 前缀计数，O(log n) 定位）
                 ▼
             块索引（首屏预算解析；其余按帧流式补全）
                 ▼
         ┌───────────────┴────────────────┐
         ▼                                ▼
   SourceEditor（行虚拟 + 词法着色）   Preview（块虚拟 + 行内 span + 表格/公式）
         └────── 共享 TextBuffer，编辑只标脏受影响行/块 ──────┘
```

## 6. 关键算法决策

| 决策 | 内容 | 为什么 |
|---|---|---|
| D1 | 4 KiB 分块 `std::string` + 每块换行偏移 `vector<uint32_t>` + 全局前缀索引 | 100 MB 单行定位不做全量扫描；编辑只重建一个块 |
| D2 | 行级 Fenwick 行高前缀和；`rendered_window` 返回可见行区间 + overdraw 2 行 | O(log n) 滚动定位，离屏行不排版/不解析 |
| D3 | 首屏只解析 2000 块或 4 ms，其余 `onFrame` 预算 2 ms 流式补全 | 100 MB 不整体物化（velora 实测整体物化 4 s / 1.5 GiB） |
| D4 | 块覆盖行范围；块高度写入 Fenwick 对应行；未解析行回退纯文本 | 行号与滚动条始终真实，解析可随时中断 |
| D5 | 行内解析在绘制期进行，缓存键 = (块 id, 缓冲修订号, 缩放, 主题) | "没人看就不算"；打字只重算可见块 |
| D6 | 撤销 = 逆操作序列（`AppliedEdit`），200 组、1 s 合并 | 不做全文快照，100 MB 编辑内存恒定 |
| D7 | 公式用 LaTeX 子集 → Unicode + DirectWrite 排版，不做完整 KaTeX | 零外部依赖、首屏无重负载；常见 `\frac`/`\sqrt`/希腊字母可用 |
| D8 | 表格编辑用 `TableModel` 纯数据操作，再按块跨度一次性写回 Markdown | 与源码双向同步，避免两套事实 |
| D9 | 公式/高亮等非首屏依赖延迟加载（首屏先画纯文本，空闲后重绘） | 借鉴 solomd，首屏稳定 < 500 ms |
| D10 | 自绘标题栏用原生 `HTCAPTION` 拖动，窗口按钮 hit-test 单独保留 | 保留 Aero Snap/双击最大化，且按钮可点击 |

---

# 第三部分：实施任务

## 7. 任务拆分（✅ 本版完成）

| # | 任务 | 产出文件 | 状态 |
|---|---|---|---|
| 7.1 | 工程骨架：CMake + 直接编译 Werfs 内核 + lunasvg | `CMakeLists.txt` / `build.ps1` | ✅ |
| 7.2 | Win32 Host：无边框、自绘标题栏命中、原生拖动/缩放、D2D/DWrite、输入分发、帧泵 | `src/host/JmarkHost.h/.cpp` | ✅ |
| 7.3 | 分块 TextBuffer：4 KiB 分块、换行索引、行定位、增量编辑、BOM/EOL | `src/md/Buffer.h/.cpp` | ✅ |
| 7.4 | 块/内联模型 + 行扫描解析器（标题/列表/引用/代码/表格/公式/hr） | `src/md/Model.h` / `src/md/Parser.h/.cpp` | ✅ |
| 7.5 | 词法高亮 + 公式子集绘制 + 表格模型 | `src/md/Highlight.h/.cpp` / `src/md/Math.h/.cpp` / `src/md/Table.h/.cpp` | ✅ |
| 7.6 | 行高 Fenwick + 视窗纯函数 + 块布局/绘制 | `src/md/Layout.h/.cpp` | ✅ |
| 7.7 | 自绘控件：标题栏（菜单/即时渲染/分栏切换/窗口按钮）/ 源码编辑 / 预览（即时渲染可直接编辑、内容栏约 A4 居中）/ 分栏条 / 状态栏 | `src/ui/Widgets.h/.cpp` | ✅ |
| 7.8 | 应用装配：文件打开/保存、模式切换、主题、菜单命令、表格工具条、示例文档 | `src/main.cpp` | ✅ |
| 7.9 | 内置示例文档 + 性能计时（首屏耗时写状态栏） | `src/md/Demo.h` | ✅ |
| 7.10 | 文档与构建脚本 | `README.md` / `CODE_PLAN.md` | ✅ |

## 8. 性能预算（目标 vs 设计）

| 指标 | 目标 | 设计手段 | 验证方式 |
|---|---|---|---|
| 100 MB 读盘 + 分块 | ≤ 120 ms | 单次 `ifstream::read`，4 KiB 分块 | QPC 计时写状态栏 |
| 首屏可交互 | ≤ 500 ms | 首屏 2000 块/4 ms 预算 + 虚拟视窗 | QPC 计时（打开→首帧） |
| 逐键编辑 | ≤ 2 ms | 单 chunk 重建 + 脏行重解析 + 可见区排版 | 状态栏帧时间 |
| 滚动 100 MB | ≤ 4 ms/帧 | Fenwick O(log n) + 离屏 spacer | 手动滚动观察 |
| 内存 | ≤ 300 MB | 不物化 AST；行高 4 B/行；块仅首屏+增量 | 任务管理器 |

> 说明：参考项目 velora 实测 100 MiB 读盘 89 ms、buffer 构建 50.6 ms；整体物化会撞 1.5 GiB/4 s 上限，因此 D3 是本版达成 500 ms 的核心。

---

# 第四部分：风险与不做

## 9. 风险登记

| 编号 | 风险 | 影响 | 缓解 |
|---|---|---|---|
| R1 | 100 MB 单行超长导致 `DrawText` 卡顿 | 首屏/滚动掉帧 | 长行按字符数截断 + 省略号；不 shaping 离屏 |
| R2 | 非 UTF-8 文件（GBK）乱码 | 中文旧文件不可用 | 检测 BOM；无 BOM 时按 UTF-8 容错，后续补编码探测 |
| R3 | 完整 KaTeX 不可得 | 复杂公式不精确 | 实现常用子集 + Unicode 近似，文档明示 |
| R4 | Werfs `TextBox` 无富文本 span | 源码模式无法按 token 着色 | 自研 `SourceEditorWidget` 直接 `DrawText` |
| R5 | 自绘标题栏与原生边框焦点冲突 | 按钮点不动 | hit-test 时按钮区返回 `HTCLIENT`，其余 `HTCAPTION` |
| R6 | DPI 缩放导致命中错位 | 高 DPI 点击偏移 | 输入统一 DIP 换算，与 SampleHost 一致 |

## 10. 明确不做（首版）

| 项 | 原因 |
|---|---|
| ECharts / 完整 Mermaid 语法 | 不引入 JS 栈；流程图仅覆盖常用 `graph/flowchart` + 节点/边子集 |
| 完整 CommonMark / GFM 合规 | 首版覆盖常用语法；不做 HTML 清洗/脚注定义等长尾 |
| 多标签 / 工作区 / Git | 后续迭代 |
| 完整 LaTeX/KaTeX、tree-sitter 全语法 | 依赖过重，违背首屏目标 |
| WebView / JS / .NET / Qt | 技术基线排除 |

---

# 第五部分：验收标准

1. `pwsh -File build.ps1` 一键产出 `build\release\JmarkRimix.exe`。
2. 启动显示自绘标题栏（品牌、文件/编辑/视图/帮助菜单、最小化/最大化/关闭、拖拽、双击最大化）。
3. 新建/打开 `.md`，源码模式逐字编辑即时反映到预览；分栏模式左右同步滚动；纯预览模式可读。
4. 示例文档完整展示：1–6 级标题、嵌套无序/有序/任务列表、引用、代码块高亮、行内/块公式、表格、链接、粗斜体删除线。
5. 表格悬浮工具条可插入/删除行列，源码同步更新。
6. 打开 100 MB 文件首屏 ≤ 500 ms（状态栏显示实测），滚动不掉帧。
7. Ctrl+N/O/S、Ctrl+Z/Y、Ctrl+C/V/X、Ctrl+F 可用；默认宣纸主题生效，
   主题可循环切换：宣纸 / 护眼 / 霓虹蓝 / 晨樱 / 薰衣草 / 奶咖 / 暗色；标题栏与任务栏使用第一版图标。

---

# 附录 A：构建与复现

```powershell
cd D:\Work\CPlusPlus\JmarkRimix
pwsh -File build.ps1                 # Release
pwsh -File build.ps1 -Debug          # Debug
.\build\release\JmarkRimix.exe       # 运行（内置示例文档）
```

# 附录 C：每版本回归基线

每个版本发布前固定跑同一份 100 MB 混合样例（多级标题、setext、长行、行内标记、
列表/任务、引用、三种代码围栏、对齐表格、单行/多行公式、中英混排、CRLF/LF 混排）。
样例由脚本生成并保留在 `build\release\perf100mb.md`，不要手工删减内容。

```powershell
pwsh -File tools/generate-regression-md.ps1   # 样例缺失时重建
pwsh -File tools/run-regression.ps1           # 构建 + 打开样例 + 响应性检查
```

脚本负责构建、启动与响应性判定；首屏/解析/帧耗时从状态栏读取，交互清单见
`tools/run-regression.ps1` 顶部注释（查找、表格工具条、分栏同步、主题、标题栏）。

# 附录 B：代码规模（预估）

| 区域 | 文件 | 行数 |
|---|---|---|
| Host | JmarkHost.h/.cpp | ~700 |
| Markdown 内核 | Buffer / Model / Parser / Highlight / Math / Table / Layout | ~2200 |
| UI 控件 | Widgets.h/.cpp | ~1600 |
| 装配 | main.cpp | ~400 |
| 计划/文档 | CODE_PLAN.md / README.md | ~450 |
