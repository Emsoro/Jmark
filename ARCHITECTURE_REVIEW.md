# JmarkRimix 代码架构评估报告

> 评估对象：`D:\Work\CPlusPlus\JmarkRimix`（Jmark 2.0.0，C++20 / Win32 / Direct2D）
> 评估日期：2026-12-11
> 参照框架：`D:\Work\CPlusPlus\Werfs` **0.14.4.0**（源码消费，`framework/src`，git HEAD `464ea87`，内置 lunasvg 3.5.0 / plutovg 1.3.3）
> 说明：本报告基于读码与静态分析，未修改任何生产代码；`CODE_PLAN.md` 中的设计目标与实测现状分开陈述。

---

## 0. 结论摘要

Jmark 是一个**用 Werfs 做渲染画布、但绕过 Werfs 应用框架**的原生 Markdown 编辑器。它在"大文件不物化、首屏预算解析、IME 中文编辑、三视图同步"上做了相当扎实的工作，架构意图（分层 + 单一事实来源 + 纯函数视窗）是清晰的；但工程实现上存在三类系统性问题：

1. **框架错配**：11 个自绘控件直接读写一个全局 `AppState`，不使用 Werfs 的 slot / DataContext / Binding / ObservableProperty；Werfs 已有的 `TabView`、`TreeView`、`ContentDialog`、`TextBox` 等被重复实现。
2. **大文件承诺被局部 O(n) 代码破坏**：每次按键重建整个 Fenwick 行高表、每次切标签/自动保存整体拷贝全文、查找整体物化全文——与 `CODE_PLAN.md` 宣称的"逐键 ≤2 ms / 内存 ≤300 MB"直接冲突。
3. **可维护性债务**：`Widgets.cpp` 3450 行、`main.cpp` 1002 行（其中 `wWinMain` ~883 行）单函数装配，无任何 C++ 单元测试，文档中的规模预估与实际偏离约 40%。

从"可沉淀为 Werfs 通用组件"的角度看，最有价值的是 **TextBuffer/行索引、Fenwick+RenderedWindow、语法高亮、代码编辑器、无边框窗口宿主、可注册主题**，前提是先为 Werfs 补上富文本 span、撤销服务、虚拟化与主题扩展点。

---

## 1. 架构现状

### 1.1 集成与构建层

- `CMakeLists.txt:36-54`：把 Werfs `framework/src/{core,mvvm,waml,render,platform}` 全部 `.cpp` 用 `file(GLOB)` 编入静态库 `wui_framework`，链接 `lunasvg/plutovg` 与 `d2d1 dwrite dwmapi windowscodecs ole32 shell32 comctl32 version uuid`。
- Jmark 本体是 `add_executable(Jmark WIN32 ...)`，只 `PRIVATE` 链接 `wui_framework`（`CMakeLists.txt:56-88`）。Werfs 源码不被修改（但注释提到"local framework fixes live in the sibling tree"，需确认同级 Werfs 是否含本地改动）。
- `build.ps1` 用 vswhere 找 VS2022 + Ninja，一键产出 `build/release/Jmark.exe`，版本写入 VERSIONINFO。

### 1.2 分层图（实际代码，而非计划）

```
┌─ 装配层  main.cpp (1002 行，wWinMain ~883 行：菜单/快捷键/标签/自动保存/图片附件/草稿恢复，全部 lambda + std::function)
├─ 应用状态  ui/AppState.{h,cpp}  全局可变的 shared_ptr<AppState>（buffer/doc/parser/rows/caret/find/undo/theme/mode/...）
├─ 持久化    app/Persist.{h,cpp}   手写 mini JSON → %USERPROFILE%\.jmark/{settings,recent,draft}.json
├─ UI 层    ui/Widgets.{h,cpp} (3450 行) 11 个 wui::Widget 子类 + 1 个 OverlayLayer，手工 Measure/Arrange/Hit/Paint，自绘滚动条
│            ├ TitleBarWidget / ToolBarWidget / StatusBarWidget / FindBarWidget
│            ├ SourceEditorWidget / PreviewWidget / SplitterWidget
│            └ WelcomeWidget / TabBarWidget / SidebarWidget / ConfirmDialog(OverlayLayer)
├─ 宿主层   host/JmarkHost.{h,cpp} (932 行) 无边框 Win32、WM_NCCALCSIZE/NCHITTEST、DPI、输入/IME/剪贴板分发、16 ms 帧泵、Overlay hosting
├─ 文档内核 md/  Buffer(4 KiB 分块+行索引) · Model(Doc/Block) · Parser(增量行扫描) · Highlight · Table
│              · MathRender(LaTeX 子集) · Mermaid(流程图子集) · Layout(Fenwick + RenderedWindow)
├─ 主题      ui/Theme.{h,cpp} 7 套主题 → wui::ThemePalette（12 个固定 Token）
└─ Werfs 内核 wui::Widget / PaintCtx / Overlay / MVVM / WAML / D2D+DWrite / lunasvg+plutovg
```

### 1.3 数据流（单一事实来源）

```
磁盘 UTF-8 → SetText(BOM 剥离 + LF 归一) → TextBuffer(4 KiB 分块, 换行偏移, 前缀计数)
   → Doc/Parser 按预算增量生成 Block（首屏 2000 块/4 ms，后续帧 2 ms）
   → RowFenwick 行高前缀和 → RenderedWindow(纯函数) → 仅可见行/块排版绘制
   → 编辑：AppState::EditAt → Buffer.Edit（只重建受影响 chunk，共享其余 chunk）→ InvalidateFrom → 下一帧 ParseBudget → 重绘
```

- 源码视图与预览视图共享同一个 `TextBuffer`，编辑只标脏受影响行/块（`Widgets.h:78-99,147-169`）。
- 表格编辑走 `TableData` 纯数据 → `SerializeTable` → 一次性写回 `TextBuffer`（`main.cpp:79-116`），避免双份事实。
- 撤销用逆操作序列 `EditOp`（200 组、1 s 合并，`AppState.cpp:142-169`），不是全文快照。

### 1.4 代码规模（实测 vs CODE_PLAN 预估）

| 区域 | 实际行数 | `CODE_PLAN.md:209-217` 预估 |
|---|---:|---:|
| `src/ui/Widgets.cpp` | 3450 行 / 154 KB | 1600（Widgets.h/.cpp 合计） |
| `src/main.cpp` | 1002 行 | 400 |
| `src/host/JmarkHost.cpp` | 932 行 | 700（h/.cpp 合计） |
| `src/app/Persist.cpp` | 362 行 | 未列 |
| md 内核合计 | ~1044 | 2200 |
| UI+host+app+装配合计 | **7078 行 / 298 KB** | ~4900（全项目预估） |

`Widgets.cpp` 单文件占该层约 49% 行数 / 52% 字节；`Widgets.cpp + main.cpp` 占约 63% 行数 / 67% 字节。

---

## 2. 优点

1. **分层意图正确，内核可脱离 UI**：`Buffer.h`、`Model.h`、`Parser.h`、`Highlight.h`、`Table.h`、`Layout.h` 不 include `Core.h`，不依赖 Win32/Werfs；`RenderedWindow()` 注释明确是"pure function, headless-testable"（`Layout.h:31-33`）。这是后续抽库/加测试的良好基础。
2. **大文件机制的"设计"到位（实现打折）**：4 KiB 分块 + 每块换行偏移 + 全局前缀索引提供 O(log n) 行定位（`Buffer.h:14-62`；P0-1 修复后 `Edit()` 只重建受影响的 chunk）；首屏预算解析 + 按帧流式补全避免整体物化 AST（`AppState.cpp:229-250`、`main.cpp:951-954`）；Fenwick 行高索引让滚动定位与行号真实，`RenderedWindow()` 是干净的纯函数（`Layout.h:10-33`）。
3. **单一事实来源 + 逆操作撤销**：源码/预览共享 buffer，表格用纯模型往返，撤销不复制全文——方向正确，内存行为可控（若修复下文 O(n) 问题）。
4. **中文/IME 链路完整**：`Widget` 层的 `ImeCaret/SetComposition/CommitComposition/CancelComposition` 在 SourceEditor/Preview/FindBar 中实现（`Widgets.h:95-99,163-167,276-280`），Host 负责 WM_IME_* 分发；组字预览占位、候选窗跟随光标均被当作一等需求。
5. **零 WebView/JS 依赖、单 exe**：完全用 `PaintCtx` + D2D/DWrite 自绘，符合 `CODE_PLAN.md` 的技术基线；`PaintCtx`/`ITextService` 是抽象接口，理论上可换 headless 后端做测试。
6. **功能完成度高**：7 套主题、Obsidian 风格标签页、目录树+大纲、分屏行锚定同步、表格悬浮工具条、公式/Mermaid/图片、窗口位置与会话恢复，README 与代码基本一致。
7. **构建可复现**：`build.ps1` + CMake 一键构建，版本写入 VERSIONINFO；回归脚本生成固定 100 MB 样例（`tools/generate-regression-md.ps1`）。

---

## 3. 缺点与技术债（按严重度）

### P0 — 与大文件性能目标直接冲突

| 编号 | 问题 | 证据 | 后果 |
|---|---|---|---|
| P0-1 | **每次编辑深拷贝整个 chunk 向量** | `Buffer.cpp:215-226`：`Edit()` 把 `ci` 之前的**每一个** chunk 和 `cj` 之后的**每一个** chunk 都 `push_back` 进 `rebuilt`（逐份深拷贝 `std::string` + `vector<uint32_t>`），随后 `Reindex()` 再 O(#chunks) 扫描一遍。这与 `Buffer.h:3-5`"只重建受影响的 chunk"的注释直接矛盾；`Append` 也只是 `Edit(size_,0,text)`（`Buffer.cpp:233`），并非 fast path | 100 MB ≈ 25,600 个 chunk，每次按键复制数万个字符串/向量并重建全部索引——"逐键 ≤2 ms"在最底层就不可能达成，是比 Fenwick 重置更根本的瓶颈<br>✅ **已修复（2026-12-11）**：chunk 改为 `std::shared_ptr<Chunk>` 且构造后不再原地修改，`Edit()` 只重建 `ci..cj` 覆盖的 chunk，前后 chunk 仅共享指针；`starts_/nlBefore_` 增量维护；EOF 追加走 `AppendChunks()` 独立快路径。 |
| P0-2 | **每次编辑重建整个行高表 + 清空半张行→块映射** | `AppState.cpp:127-140` `InvalidateFrom()`：`rows.Init(buffer.LineCount(), kLineHeight)`，并从 `firstLine` 到末尾逐行写 `lineToBlock[l] = -1` | 每次按键 O(总行数)，且与 P0-1 叠加<br>✅ **已修复（2026-12-11）**：新增 `RowFenwick::Resize()`（按新增/删除行做 O(Δ×log n) 的 Fenwick 更新，保留已有行高）；`InvalidateFrom()` 用 `lower_bound` + `blocks.resize()` 一次性截断块表，不再逐行清 `lineToBlock`（`Doc::BlockForLine` 改为校验块跨度，陈旧条目自动视为未解析）。 |
| P0-3 | **编辑后 `lineToBlock` 不扩容，插入的行永远拿不到块映射** | `AppState.cpp:127-140` 从不 `resize()`；`Parser.cpp:73` 只写 `< lineToBlock.size()` 的索引；`Model.h:49-53` 越界返回 `nullptr`；预览用"回退纯文本"掩盖（`Widgets.cpp:2262-2281`） | 插入行后，直到 `SetText/Restore` 重新 `Doc::Reset` 为止，新行在预览中始终是无解析的裸文本——功能性 bug，不只是性能问题<br>✅ **已修复（2026-12-11）**：`InvalidateFrom()` 先 `lineToBlock.resize(buffer.LineCount(), -1)` 再解析，插入/删除行都会同步行数。 |
| P0-4 | **每次标签切换/自动保存整体拷贝全文** | `AppState.cpp:62-92` `Capture()`：`s.text = buffer.Slice(0, buffer.Size())`；`main.cpp:365,373-390,392-404,421-439` 多处调用 | 每标签一份完整文本副本；多标签打开多个大文件时内存线性增长，"≤300 MB"不成立<br>✅ **已修复（2026-12-11）**：`DocSnapshot::text` 改为 `std::shared_ptr<const BufferSnapshot>`，`Capture()` 只复制 chunk 指针（100 MB ≈ 0.19 ms），`Restore()` 直接装载共享 chunk；自动保存用 `BufferSnapshot::WriteTo()` 分块流式写盘。 |
| P0-5 | **查找/替换整体物化全文** | `AppState.cpp:252-280` `RefreshFindMatches()`：`const std::string text = buffer.Slice(0, buffer.Size())`，再 `std::regex` 全量扫描；完全绕过 `TextBuffer::Find`（`Buffer.h:41`，本身还有"匹配串 >≈8 KiB 永远找不到"和仅 ASCII 的大小写折叠限制，`Buffer.cpp:151-188`） | 100 MB 文档一次 Ctrl+F 就分配 100 MB + 全量正则，阻塞 UI<br>✅ **已修复（2026-12-11）**：普通查找按 64 KiB 窗口 + 匹配串长度重叠做流式扫描（大小写语义与原先一致），正则按 64 KiB 窗口 + 8 KiB 重叠扫描，均不再整体物化，并限制 20,000 条命中以约束内存。 |
| P0-6 | **文档保存不检查失败、不原子写、内存峰值翻倍** | `AppState.cpp:217-227` `SaveFile()` `Slice(0, Size())` 后 `out.write(...)`，随后无条件 `return true`——**不检查流状态**；而设置持久化反而用了 `WriteFileAtomic`（`Persist.cpp:35-51`），两者标准不一致 | 磁盘满/只读等错误被静默吞掉；写出大文件峰值 ≈ 2×文件大小；异常中断可能损坏原文件<br>✅ **已修复（2026-12-11）**：新增 `WriteTextAtomic()`（临时文件 → 写入校验/Flush → `rename` 覆盖，失败清理临时文件并返回 false），`SaveFile()` 与标签自动保存都改走该路径，buffer 分块流式写出。 |
| P0-7 | **编辑后查找偏移可能失效** | `AppState.cpp:142-169` `EditAt()` 不刷新 `findMatches`；`Restore()` 里才 `RefreshFindMatches()`（`AppState.cpp:115`） | 查找命中列表基于旧偏移，替换/跳转可能落在错误位置（需结合 FindBarWidget 调用时序复核）<br>✅ **已修复（2026-12-11）**：`EditAt/Undo/Redo` 调用 `AdjustFindAfterEdit()`，按编辑的 offset/长度平移后段命中、丢弃与编辑重叠的命中并同步 `findHit/findPos`；`ReplaceAll` 改为遍历编辑前的 offset 副本（`EditAt` 现在会改写 `findMatches`）。 |

> **P0 修复验证（2026-12-11）**：`Buffer` 与 `AppState`（Parser/Fenwick）以独立无头程序对真实源码做了回归：随机 12 万次编辑/行索引抽查全部与参考字符串一致；93 MB / 190 万行文档中逐键 `Edit` 0.29 ms、换行增删 0.31 ms、`Snapshot` 0.19 ms、`Restore` 0.40 ms，而旧的 `RowFenwick::Init` 需 3.96 ms 且每键都执行；`InvalidateFrom` 后插入行能立即拿到块映射，查找偏移在插入/替换/撤销后保持正确，原子保存对不存在的目录返回失败且不留下半成品文件。GUI 侧验证了快照恢复的分屏/预览渲染正常。

### P1 — 架构与可维护性

6. **Werfs 被当作画板，而非应用框架**。所有控件持有 `shared_ptr<AppState>` 并直接读写（仅 `Widgets.cpp` 中 `state_->` 出现 100+ 次，如 `:698,756,846-848,942,1033-1038,1122-1123,1208`），完全不用 `Widget` 的 slot / `DataContext` / `AddBinding`（`Werfs Widget.h:60-100`）； MVVM 仅 `main.cpp:220` 用 `RelayCommand` 当命令容器，**没有** `ObservableProperty` / `ObservableList` / `Binding` 的实际使用。结果：没有内建变更传播，靠 `InvalidateRect` + 各控件自行比较 `doc.revision` 缓存（`Widgets.cpp:846-848,998-1000`），状态与视图强耦合、难以单测。

7. **巨型文件与 god function**。`Widgets.cpp` 3450 行容纳 12 个类，每个类自己写 `Hit()` + hover/pressed + 滚动条几何 + 绘制（`PaintBlock` 单函数 ~277 行）；`main.cpp` 的 `wWinMain`（~883 行，文件共 1002 行）塞入标签 CRUD、菜单构造、文件对话框、图片附件、自动保存、草稿恢复、快捷键表等几十个 lambda，大量 `[&]` 捕获栈上对象（`main.cpp:125-135,200-216,351-390,468-494,742-860,920-999`）。生命周期依赖 "wWinMain 不退出"，可读性与可测性差。`ApplyTableCommand`（`main.cpp:60-116`）把表格业务逻辑放在装配层。

8. **重复造轮子（程度不一）**。Werfs 已有 57 个注册控件与完整 overlay/MVVM 体系：`TabView`（动态宽度/关闭请求/dirty/横向滚动，`Controls.h:1235-1299`）、`TreeView`（`:1117-1183`）、`MakeDialogLayer`（最多 3 按钮、Esc→cancel 默认安全、`Controls\Overlay.h:83-97`）、`ContentDialog`（`:1594`）、`TextBox`（IME、选区、剪贴板、软换行，`Controls.h:553-651`）、`ScrollViewer`、`MenuBar`、`CommandBar`、`ToolTip`。Jmark 又写了 `TabBarWidget`、`SidebarWidget`、`ConfirmDialog`、`FindBarWidget`（含第三套 IME 文本输入）和 `PaintScrollbar`/`ScrollGeomFor`。其中 **`ConfirmDialog` 与 `FindBarWidget` 的重复最不必要**（框架 dialog 与 TextBox 已够用）；`TabView`/`TreeView`/`TextBox` 确实缺 hover 关闭、文件树过滤、span/undo，应走"增强框架控件"而非完全自研。所有重复共同带来大量手写的命中测试与绘制代码。

9. **分层泄漏**。`MathRender.h:9,16` 与 `Mermaid.h:10,65` 直接 include Werfs `Core.h`，API 参数是 `wui::PaintCtx` / `wui::Color`；`Theme.h:6,19` 同理。所谓"md 内核"并非全部 headless，公式/图表模块无法脱离 Werfs 做纯逻辑测试。

10. **零 C++ 测试**。仓库没有 gtest/Catch2/CMake test target；`tools/run-regression.ps1` 是"构建 + 启动 + 人工清单"（注释里逐条人工检查），没有对首屏 500 ms / 逐键 2 ms 的自动断言。关键纯函数（`TextBuffer::Edit`、`RowFenwick`、`RenderedWindow`、`Parser`、`Table`）无覆盖率。 ✅ **已修复（2026-12-12）**：新增无头测试目标 `JmarkTests`（`tests/Tests.cpp`，自带极简 `TEST/CHECK` 头，无外部依赖）与 `build.ps1 -Tests`，**29 项全绿**，覆盖 `TextBuffer`（行索引、跨 4 KiB 分块、编辑后 chunk 共享、快照/恢复、UTF-8 游标与 `AlignDown`）、`Parser`（十种块、预算、表格跨度）、`RowFenwick`+`RenderedWindow`、表格往返与增删行列、代码高亮、公式转写；界面侧用与宿主相同的调用驱动 `RootWidget` 布局、标签页、侧栏、编辑器（输入/回车/退格/撤销/全选复制/输入法提交/鼠标定位）、查找替换、标题栏回调；渲染侧把预览真实绘制进 `RecordingPaintContext` 并断言标题/粗体/表格/公式的绘制操作。**仍未做**：首屏 500 ms / 逐键 2 ms 的性能断言与 `tools/run-regression.ps1` 的人工清单自动化。

11. **主题实现存在 dead code**。`Theme.cpp:57-59` 定义的 `kObsidian`（Dracula 配色）从未被使用：`MakeThemePalette()` 在 `:124-125` 对 `Theme::Dark` 直接 `return wui::DarkPalette()`。结果"曜石"主题实际上是 Werfs 默认深色，与注释及 `Mermaid` 的 `DiagramDesignDarkStyle()` 语义色可能不一致。

12. **弹窗/错误处理不统一**。`main.cpp:288-296` 帮助、`:788-790` 要求先保存、`:796-812` 图片失败警告仍用原生 `MessageBoxW`，与自绘 `ConfirmDialog` 的视觉语言割裂；文件 IO 多数只返回 `bool`，没有统一错误模型。

13. **硬编码常量散布**：`kLineHeight=21`（`AppState.h:150`）、`kTitleHeight=40`（`Widgets.h:20`）、`ToolBarWidget::Buttons()` 中的绝对坐标（如 `Widgets.cpp:756` 的 470）、字号、滚动条几何、颜色等没有集中到布局/主题参数，DPI 与主题适配靠手工换算。

14. **缓存无淘汰策略**：`PreviewWidget::imageCache_`（`Widgets.h:221`）只增不减，长会话中大量图片会持续增长。

15. **文档滞后**：`CODE_PLAN.md:166-168` 把"多标签/工作区"列为"首版不做"，代码已实现标签页；附录 B 的规模预估与实际偏离 ~40%（见 1.4）。

16. **行内解析不在 md 层，与计划不符**：`CODE_PLAN.md:74,108` 把"内联解析 + 缓存"放在文档/布局层，实际 `Model.h:24-34` 的 `Block` 没有任何 span 子结构，行内标记由 UI 层临时的 `Segment`/`ParseInline`（`Widgets.cpp:477-566`，位标志 1 bold / 2 italic / 4 strike / 8 code / 16 link / 32 highlight）在绘制时现算现画。领域逻辑渗漏到视图层，无法缓存/单测。

17. **Markdown 解析器的已知缺口**（均非 CommonMark 完整实现）：每行普通文本生成一个独立 `Paragraph`，无软换行合并、无 quote/list 的 lazy continuation、无缩进代码块、无嵌套块树（只有 `level` 整数）、无脚注/HTML/引用定义（`Parser.cpp:136-148,311-319`）；表格超过 512 行静默截断（`Parser.cpp:143`）；`$$` 闭合条件是任意以 `$$` 开头的行（`Parser.cpp:129`）；setext 标题要求前一段落恰好紧邻上一行（`Parser.cpp:154`）。`ParseMore` 每 32 行才检查一次时间预算（`Parser.cpp:84`），长行超出预算时无法中断。

18. **字节/UTF-8 边界不严谨**：`CharCount` 仅统计非续字节且不校验 UTF-8（`Buffer.cpp:11-17`）；chunk 按字节切分会切断码点（`Buffer.cpp:38-40`），`Slice` 可返回半个码点（调用方如 `main.cpp:365,749` 正是如此）；`nlBefore` 是 `uint32_t`（`Buffer.h:17`），约 42.9 亿换行后溢出；`At()` 越界时合成 `'\n'`（`Buffer.cpp:71`）会掩盖索引错误。

19. **高亮在两视图中不一致**：源码视图每行重置 `bool inComment = false`（`Widgets.cpp:1166`），预览视图却跨行传递块注释状态（`Widgets.cpp:2028`）；Python `#` 注释与 Rust `#` 属性都被归为 `Preproc`（`Highlight.cpp:92`）；无多行字符串/原始字符串支持；语言表硬编码（`Highlight.cpp:20-55`），新增语言需改代码且无缓存，每次绘制重新 lex（`Widgets.cpp:1149-1167,2028-2051`）。

20. **公式与图表能力有限**：`MathToDisplay` 是纯字符串转写——`\frac{a}{b}`→`(a)/(b)`、`_` 仅把分组接到基线、`\left/\right` 被丢弃、未知命令丢掉反斜杠（`MathRender.cpp:67-94,96-113`），`PaintMath` 只是一次 `DrawText`，没有分数线、根号、上下限、矩阵（`MathRender.cpp:121-128`），且递归实现有深栈风险。Mermaid 仅支持 `graph/flowchart` 的 LR/RL 方向与四种节点形状，无 subgraph/classDef/自动换行，布局用最长路径松弛且环无界（`Mermaid.cpp:253-265`），焦点节点固定为最后一个 Oval（`Mermaid.cpp:330-333`），标签遮罩固定 64×18（`Mermaid.cpp:385-391`），每次绘制重新解析+布局+测量（`Widgets.cpp:1998-2017`）。

21. **表格往返与 caret 细节**：`Table::IsDelimiter`（`Table.cpp:34-45`）是死代码；`:---` 左对齐在往返后丢失（`Table.cpp:68-72` vs `47-51`）；转义管道符不支持（`Table.cpp:20-23`）；`Table.cpp:6` 为 UTF-8 转换引入 `Core.h`，使纯数据模块依赖 Werfs；`main.cpp:108-109` 在无数据行时把 caret 放到表头行，`TableCellOffset` 只跳过管道后的前导空格、未跳过尾随分隔空格。

22. **Fenwick 的注释与数值精度**：`Layout.h:21` 注释称"4 bytes/row"，实际 `heights_` + `tree_` ≈ 8 bytes/row；`total_` 由反复 `+= delta` 累积（`Layout.cpp:31`），长会话会有浮点误差；行高在 `Paint` 中被回写（`Widgets.cpp:2297-2299`），布局反馈发生在绘制之后，配合每次按键的全量重置会造成滚动跳动（`paintedThrough` 绕过方案见 `Widgets.cpp:2262-2267`）。

23. **死代码 / 未接线成员**：`TitleBarWidget::OnMenu` 在 `main.cpp:612` 被赋值但控件从不调用；`TitleBarWidget::OnWindowButton`（`Widgets.h:38`）与 `icon_/iconTried_`（`:50-51`）从未被使用；`ToolBarWidget` 在 `RootWidget::Arrange` 被排到零矩形（`Widgets.cpp:3403`，`kToolH=0` 于 `:41`），其 `OnMenu` 只在表格场景被触发却不可见；`PreviewWidget::LayoutCache/cache_`（`Widgets.h:174-177,222`）声明后全仓未使用；`JmarkHost.cpp` 重复 include `Widgets.h`（`:3` 与 `:25`）。

24. **`ConfirmDialog` 的 Esc 语义比框架弱**：它把 Esc 映射到**最后一个按钮**（`Widgets.cpp:2738`），而 Werfs `MakeDialogLayer` 明确把 Esc 指向 cancel 按钮、"so a keyboard user cannot accidentally confirm a destructive action"（`Overlay.h:90-93`）。删除文件等破坏性确认若把"删除"放在末位，按 Esc 会误删——这是安全问题，也是重复造轮子的直接代价。

25. **Host 相对 Werfs SampleHost 的能力回退**：`JmarkHost` 明显派生自 `SampleHost`（D2D 画上下文、16 ms 帧泵、DPI、输入分发、IME 均为镜像实现，`JmarkHost.cpp:152-155` 自述"Mirrors Werfs' SampleHost HwndPaintContext"），但丢掉了：IME 重入保护（`SampleHost.cpp:75-79,786-840` 明确记录嵌套 `ImmSet*` 会崩溃）、`WM_IME_NOTIFY`（候选窗在候选列表打开/变化时不会重新定位）、`WM_KEYUP`、中键平移、overlay 捕获标志（`SampleHost.cpp:713-731` vs `JmarkHost.cpp:571-583`，菜单刚关闭时释放事件会投递给下方控件）、按键分发期间持有强 `WidgetPtr`、位图 clip 与 `PushTransform/PopTransform`。此外初始创建 target 时未 `SetDpi`（`:417-430`），`Paint()` 每次都 `ForceLayout`（`:432-460`），导致仅重绘时也重算布局。

26. **资源与全局状态泄漏**：`CreateWin32ClipboardService()`（`JmarkHost.cpp:329`）和 `CreateWin32TextInputService(hwnd)`（`:674`）返回的裸指针从未 delete，退出时只是 `Set(nullptr)`（`:411-413`）；`JmarkHost::instance_` 退出时不复位；`PreviewWidget::imageCache_` 连失败的 `nullptr` 也缓存且永不重试/淘汰（`Widgets.cpp:1503-1515`）；`glyphWidths_` 无上限；`Persist.cpp:25` 硬编码回退路径 `C:\Users\Mason`；`WriteFileAtomic` 失败静默、`CreateWindowExW` 失败只 `fprintf(stderr)`（WIN32 程序无控制台，用户不可见）。

27. **Unicode 与 IME 边界**：`NextUtf8`（`Widgets.cpp:409-415`）把辅助平面码点（emoji）映射为 `U+FFFD`，显示与测量均错误；CJK 判断用 `ch > 0x2E80`（`:245-257,889`）属启发式；`SourceEditorWidget::SetComposition` 在"预览回调"里删除选区并改动文档（`Widgets.cpp:1459-1470`），职责错位；`FindBarWidget::OnKeyDown` 的退格直接改 `ActiveText()`（`:2650-2653`），只靠 host 在合成期吞按键来兜底。

28. **配置健壮性**：`state->OpenFile(startup)` 忽略失败（`main.cpp:146`）；`RefreshFindMatches` 吞掉 `std::regex_error`（`AppState.cpp:268-270`）；格式错误的 JSON 静默回落默认（`Persist.cpp:230-264`）；`assetsDirForDoc` 在 `create_directories` 失败后仍返回 assets 路径（`main.cpp:764-767`）。

---

## 4. 待改进清单（按优先级）

> **方向修正（2026-12-12）**：原先第 10 条提出"抽出纯内核库 `jrim_core`、不链接 Werfs"，这个目标与后期路线冲突——后期路线是**优先复用 Werfs 框架、避免重复造轮子**。因此本节条目按新口径解释为：能交给 Werfs 的能力一律回流/改用框架实现（`TextBuffer`、`Highlight`、`ThemeRegistry`、`Navigation`（FileTreeView/OutlineView）、`StatusBar`、`FindReplaceBar`、`TabView` 皮肤、`MakeDialogLayer`、`AppWindow`/`ImePipeline`），Jmark 侧只保留 Markdown 语义与编辑器交互这类真正属于本产品的逻辑；测试也走"逻辑放进框架 → 由 `waml_tests` 覆盖"，而不是另起一套内核库和测试工程。
> 状态标记：✅ 已落地 · 🟡 部分完成 · ⬜ 未开始。

### P0 — 先修性能与正确性

1. **改造 `Buffer::Edit`**：只重建 `ci..cj` 区间的 chunk，直接复用前后 chunk 的 `shared_ptr`/不可变对象（或拷贝时按引用计数共享），并把 `Reindex()` 改为对 `starts_`/`nlBefore` 的增量更新。这是"逐键 ≤2 ms"的**前置条件**，优先于其他优化。 ✅ **已修复（2026-12-11）**：chunk 变为 `shared_ptr<Chunk>` 共享（构造后不可变），`Edit()` 只重建受影响区间并增量更新 `starts_`/`nlBefore_`，EOF 追加走独立快路径。
2. **改造 `InvalidateFrom`**：按受影响行区间做局部失效——Fenwick 用"区间增量更新"代替 `Init` 全量重建；`lineToBlock` 必须 `resize()` 到新的 `buffer.LineCount()`（修复插入行无块映射的 bug），并用脏区间 + 块跨度局部重建，而不是从 `firstLine` 清到末尾。目标是让每次按键成本与改动行数相关，而非与文件大小相关。 ✅ **已修复（2026-12-11）**：`RowFenwick::Resize()` 取代 `Init()`；`lineToBlock` 随行数 `resize()`；块表用 `lower_bound + resize` 一次性截断，陈旧行映射由 `Doc::BlockForLine()` 的跨度校验兜底。
3. **消除全文快照**：
   - `Capture()` 改为写时复制（chunk 共享 + 修订号）或仅保存必要元数据 + 路径，切标签时重新打开/增量同步；
   - 自动保存直接写活动 buffer 的脏 chunk，避免为每个标签保存完整 `text`；
   - 查找使用 `TextBuffer::Find` 的分块扫描 + 增量结果（先修掉"匹配串 >≈8 KiB 找不到"和仅 ASCII 折叠的限制），正则场景限制在可见/已加载区间并给出"继续查找"语义。 ✅ **已修复（2026-12-11）**：`DocSnapshot` 持有 chunk 共享的 `BufferSnapshot`；自动保存/另存为按 chunk 流式写出；查找改为 64 KiB 窗口流式扫描（普通查找大小写语义不变，正则带重叠窗口），不再整体物化。
4. **原子保存**：写临时文件 → `FlushFileBuffers` → `rename` 覆盖；错误统一走 `ConfirmDialog`。 ✅ **已修复（2026-12-11）**：新增 `WriteTextAtomic()`（临时文件 → 写入校验 + Flush → `rename` 覆盖，失败清理并返回 false）；错误提示仍沿用现有路径。
5. **查找偏移失效**：`EditAt` 后按 edit 的 offset/长度增量修正 `findMatches`，或标记脏并在下一次 `FindNext` 时重建。 ✅ **已修复（2026-12-11）**：`AdjustFindAfterEdit()` 在 `EditAt/Undo/Redo` 中平移后段命中、丢弃重叠命中并同步 `findHit/findPos`。
6. **字节/UTF-8 边界**：改用带校验的 UTF-8 游标，避免 `Slice` 切出半个码点；`nlBefore` 升为 `size_t`；去掉 `At()` 的合成 `'\n'`，让越界显式失败。 ✅ **已修复（2026-12-12）**：`At()` 越界/越块一律返回 `'\0'`（不再伪造 `'\n'`）；`nlBefore_` 与快照里的 `nlBefore` 由 `uint32_t` 改为 `size_t`（`LineStart` 目标与比较器同步）；新增 `TextBuffer::AlignDown()`，复制选区与剪贴板取文都先对齐到码点边界，`Slice()` 不会再吐出截断的 UTF-8 尾部。严格的非法序列校验（拒绝错误编码）仍不在范围内。
7. **行内解析回流到 md 层**：把 `Segment`/`ParseInline` 升级为 `Model.h` 中的 inline span 模型并纳入 revision 缓存，消除视图层领域逻辑。 ⬜ **未开始**：`Segment`/`ParseInline` 仍在 `Widgets.cpp`（解析与 DWrite 绘制耦合在一起），按新口径应由 Werfs 补齐富文本 span 能力后由 Jmark 消费，而不是在 Jmark 内部再造一套 span 模型。

### P1 — 结构性重构

8. **拆分 `AppState`** 为三个对象（`Document` / `EditorViewModel` / `Workspace`），控件只依赖所需切片，用 `ObservableProperty` + Binding 替代全局读写。 ⬜ **未开始**：当前 `AppState` 仍是单一全局状态，`state_->` 在 `Widgets.cpp` 中是主要耦合来源。
9. **拆分文件**：`Widgets.cpp` 按控件拆分、`main.cpp` 拆出 `Application`/`CommandRouter`/`FileService` 等。 ⬜ **未开始**：拆分与第 12 条的"控件换用 Werfs 实现"重叠，计划随替换一起进行（被替换掉的自研控件不再需要拆文件）。
10. **【目标已修正】优先复用 Werfs 框架，不再抽独立内核库**。原目标"抽出纯内核库 `jrim_core`（Buffer/Model/Parser/Highlight/Table/Layout）、不链接 Werfs"取消，改为：
    - **已回流到 Werfs、Jmark 应直接使用**：`wui::TextBuffer`（分块文本 + 行索引）、`wui::Highlight`（`KeywordHighlighter`/`LanguageRegistry`）、`wui::ThemeRegistry`（具名主题 + 可注册 palette）、`wui::FileTreeView`/`wui::OutlineView`（目录与大纲）、`wui::StatusBar`、`wui::FindReplaceBar`、`wui::TabView` 的 `TabStyle` 皮肤、`wui::MakeDialogLayer`、`wui::AppWindow` + `ImePipeline`；
    - **Jmark 只保留**：Markdown 解析（段落/标题/列表/表格/公式/Mermaid）、编辑器交互（光标、选区、表格内编辑、分屏同步）、文档持久化策略；
    - **测试策略随之一致**：能力下沉到框架后由 Werfs 的 `tests/Tests.cpp`（当前 311 项）覆盖；Jmark 自身保留一份无头套件 `tests/Tests.cpp`（当前 29 项，`JmarkTests` / `build.ps1 -Tests`），只测"Jmark 特有"的部分——文档内核、控件交互场景、Markdown 渲染，不再另建 `jrim_core` + gtest/Catch2 工程。
    - 🟡 **进行中**：`ConfirmDialog` → `MakeDialogLayer`（本次完成，见第 12 条）；其余控件的替换尚未开始。
11. **统一滚动/焦点/命中逻辑**：把 `ScrollGeomFor`/`PaintScrollbar`、hover/pressed 状态机抽成公共基类或工具；给 host 增加 `ICaptionProvider`/`IContextMenuProvider` 接口，去掉对具体 widget 的 `dynamic_cast`。 ⬜ **未开始**：按新口径，滚动条与命中测试应优先落到 Werfs 控件里（换用 `ScrollViewer`/`TreeView` 后这部分重复代码自然消失），host 侧的 `dynamic_cast` 用框架的 `OnContextMenuRequest` 等契约替代。

### P2 — 框架回流与体验

12. 用 Werfs `TabView` / `TreeView` / `MakeDialogLayer` / `ContentDialog` / `TextBox` 替换自研控件，或把 Jmark 的 Obsidian 交互**回流**为 Werfs 控件能力（见第 5 节）。**优先删除 `ConfirmDialog` 并改用 `MakeDialogLayer`**，同时修正 Esc→cancel 的安全语义。 🟡 **部分完成（2026-12-12）**：`ConfirmDialog` 已删除，`JmarkHost::ShowConfirm` 改为 `wui::MakeDialogLayer` + `PrepareDialogLayerSizing`（第一个按钮为 accent、最后一个为 cancel，Esc 报告 cancel 索引，与原有 `result != 0` 语义一致，已实测「恢复未保存的内容」弹窗）。剩余：`TabBarWidget`→`TabView`（Obsidian 皮肤已回流）、`SidebarWidget`→`FileTreeView`/`OutlineView`、`FindBarWidget`→`FindReplaceBar`+`TextBox`、`StatusBarWidget`→`StatusBar`。唯一保留的自绘 overlay 是「关于」卡片（`AboutLayer`）：它以应用 Logo 为主体，框架对话框只画文字，没有可用的插图位；除此之外的弹窗一律走框架。
13. **对齐 SampleHost 的 IME/overlay 契约**：补 `ImeMessageScope` 重入保护、`WM_IME_NOTIFY` 候选窗重定位、overlay 捕获释放、初始 `SetDpi`；修复平台服务裸指针与 `instance_` 的生命周期。 🟡 **大部分已在框架侧落地（2026-12）**：Jmark 现在通过 `wui::CreateWin32TextInputService` + `TextInputSystem` 走框架的 IME 管线（重入保护与候选窗定位由框架负责）。Jmark 仍保留自己的 borderless host，因此 `JmarkHost::instance_` 与平台服务的裸指针生命周期问题仍在，未改成 `wui::AppWindow`。
14. 修复 Dark 主题分支，把 7 套主题做成 Werfs 可注册的 palette/token，公式与 Mermaid 语义色也走 token。 🟡 **框架侧已完成（2026-12）**：`wui::ThemeRegistry` 内置 Light/Dark + 七套配色（Paper/Mint/Neon/Bloom/Lilac/Mocha/Luxury），可用 `Register` 覆盖或新增，`AppWindow::SetThemeId` 按名切换。**Jmark 侧尚未切换**：仍由 `src/ui/Theme.cpp` 自己拼 `wui::ThemePalette`（`Theme::Dark` 直接返回 `wui::DarkPalette()`），公式/Mermaid 语义色也还没走 token。
15. 编码探测（GBK/BOM）、辅助平面 emoji 支持、长行省略号策略、`imageCache_`/`glyphWidths_` LRU 淘汰、后台解析线程 + 取消机制。 🟡 **进行中（2026-12-12）**：长行省略号已落地（`Ellipsize()`，大纲/目录行单行省略）；`glyphWidths_` 加 4096 项上限并整体丢弃、`imageCache_` 改为 32 张上限的先进先出淘汰（`imageOrder_`），不再随文档无限增长。**未做**：GBK/BOM 编码探测、辅助平面 emoji 宽度与裁剪、后台解析线程 + 取消。
16. 补齐 CommonMark/GFM 长尾脚注、HTML 清洗等（若产品需要），并在 README 明确能力边界。 ✅ **README 已补（2026-12-12）**：新增「能力边界」一节，逐项列明支持/不支持的语法与输入形态（含 `$…$` 公式、` ```mermaid `、表格、任务列表，以及脚注/HTML/参考式链接等未支持项），后续补语法前先对齐该清单。

---

## 5. 哪些组件可以升级成 Werfs 通用组件

> 判据：①脱离 Markdown 语义仍有用；② API 可泛化；③回流成本/收益合理。
> "前置条件"指 Werfs 需要先补的能力。
> **状态**：✅ 已落地（Werfs 0.22，2026-12）· 🟡 部分落地 · ⬜ 未开始。当前 **10 项完成 / 1 项部分 / 6 项未开始**。

| 优先级 | 状态 | Jmark 现有组件 → Werfs 形态 | 复用价值 | 前置条件 / 风险 |
|---|---|---|---|---|
| 高 | ✅ | `TextBuffer`（`md/Buffer.h`）+ 行索引 → `wui::TextBuffer`（core，headless） | 日志查看器、IDE、任何大文本编辑都可用；现有 API 已泛型 | 已落地：4 KiB 分块 + O(log n) 行索引 + `TextSnapshot` 共享 chunk；仍缺增量 `Find` 的正则语义 |
| 高 | ✅ | `RowFenwick` + `RenderedWindow`（`md/Layout.h`）→ `wui::Virtualizer` + `wui::VariableList`（core） | 虚拟列表/日志/表格滚动共用；已是纯函数 | 已落地；仍缺跨视口锚定与横向列表 |
| 高 | 🟡 | `SourceEditorWidget`（虚拟行 + 词法 span + 撤销 + IME）→ `wui::CodeEditor` / `TextView` | 最大件：任何代码/日志/文档编辑都需要 | 只读一半已由 `wui::RichText`+`Run` 承接；编辑态/撤销/词法高亮仍缺 span 与撤销服务 |
| 高 | ✅ | `JmarkHost` 无边框窗口 + `RootWidget::IsCaptionPoint` → `wui::AppWindow`（platform） | 任何自绘窗口应用都需要标题栏、Aero Snap、DPI 命中分区、16 ms 帧泵、IME 分发、窗口位置记忆 | 已落地；示例宿主退化为薄 shim |
| 中高 | ✅ | `Highlight`（`md/Highlight.h`）→ `wui::ISyntaxHighlighter` + `SyntaxSpan` + `LanguageRegistry` | 编辑器/代码查看器通用；现已有干净的 `Tok/TokKind/Lang` 抽象 | 已落地：词法规则保留、语言变数据（`KeywordSet` 或自定义 highlighter 按 id/扩展名注册）；仍缺词法缓存 |
| 中高 | ✅ | `Theme`（7 套 + 语义色）→ `wui::ThemeRegistry`（具名主题表 + 可注册 palette） | 任意应用可换肤；不只是 `ThemeKind{Light,Dark}` | 已落地：Light/Dark + 七套 Jmark 配色（Paper/Mint/Neon/Bloom/Lilac/Mocha/Luxury，最后一套原名 Obsidian），`Register` 可覆盖内置项与自带名字，`AppWindow::SetThemeId` 按名切换并同步 dark 标志；token 仍是 12 个固定语义色 |
| 中 | ✅ | `TabBarWidget` → 升级现有 `TabView` | Werfs 已有超集雏形（动态宽度、关闭请求、dirty） | 已补 `TabStyle` 三皮肤、悬停 `×`、右键菜单、宽度收窄；仍缺拖拽重排/多行标签 |
| 中 | ✅ | `SidebarWidget`（文件树 + 大纲）→ 新增 `FileTreeView` / `OutlineView`（模型 + 可注入 `IFileSystem`） | 文件系统浏览通用 | 已落地为两个独立导航控件（未改 `TreeView` 本身）：扩展名过滤、懒展开、`OnOpen`/`OnContextMenuRequest`、行内省略与滚动；仍缺文件系统变更监听与拖放 |
| 中 | ✅ | `FindBarWidget`（查找/替换/正则/标记）→ `wui::FindReplaceBar`（由 `TextBox`+`ToggleButton`+`Button` 组合） | 文档/编辑器通用；可消除第三套 IME 实现 | 已落地；仍缺标记（mark）语义与命中高亮（依赖 `TextBox` 的 span） |
| 中（实为"去重"） | ⬜ | `ConfirmDialog` → 直接复用 `MakeDialogLayer`（`Overlay.h:83-97`）或 `ContentDialog` | 框架已有安全默认语义，无需自绘；可删约 117 行 | **应用侧**待替换；需确认 window-space 锚点/遮罩样式一致 |
| 中 | ✅ | `SplitterWidget` → `wui::Splitter` | 双栏布局通用 | 已落地（`Value` 双向 + 窗口坐标增量） |
| 中 | ✅ | `StatusBarWidget` → `wui::StatusBar` | 通用分段状态栏 | 已落地；演示在 `samples/editor` |
| 中 | ⬜ | `TableData` + `Parse/Serialize`（`md/Table.h`）→ `wui::TableModel` / `DataTable`（model 层） | 表格编辑通用；Markdown 序列化留应用侧 | 分清"通用数据模型"与"Markdown 方言序列化"边界 |
| 中 | ⬜ | `MathRender`（LaTeX 子集 → 绘制）→ `wui::MathView` | 任何文档控件可显示公式 | 需把输出改为与 PaintCtx 解耦的绘制指令（便于测试/缓存） |
| 中 | ⬜ | `Mermaid`（图解析 + LR/TB 布局 + 主题色）→ 扩展 `Chart` 为 `DiagramView` | 流程图/关系图通用 | `Chart` 面向数据图表，非节点-边布局；需新增布局算法 |
| 中 | ⬜ | `Persist`（mini JSON + settings/recent/draft）→ `wui::SettingsService`（platform） | 任何应用都要设置/最近文件/草稿 | 建议改用成熟 JSON 库或明确转义/兼容策略 |
| 低 | ⬜ | 剪贴板 DIB → PNG + assets 目录 → `wui::ClipboardImage` / `ImageIO`（platform） | 富文本编辑器通用 | Werfs 已有解码，缺编码与落盘策略 |

### 5.0 已落地清单（Werfs 0.22，2026-12）

> 上表 ✅ 六项的具体落点与能力边界。由后往前看即可知道每项"回流到什么程度"。

- **`wui::VariableList` + `wui::Virtualizer`**（`core/Virtualization.h`）← `RowFenwick` + `RenderedWindow`：`IItemExtentProvider` 提供行高（模型 `RowHeight`），`Virtualizer` 维护前缀和并提供 `OffsetOf/IndexAt/Compute/MaxOffset`（含 overscan 语义），与轴向无关（X/Y 同一套数学）；控件层仍只有纵向列表。
- **`wui::AppWindow`**（`platform/AppWindow.h` / `AppWindowWin32.cpp`）← `JmarkHost` 无边框外壳：`WindowDesc{borderless,titleBarHeightDip,titleBarDragTest,minWidthDip,minHeightDip,placementPath}` + `AppHooks`；`WM_NCCALCSIZE`、`WM_NCHITTEST`（缩放边/拖动区/自绘按钮分区）、`WM_GETMINMAXINFO`、DWM 圆角、placement 记忆齐备；`samples/shared/SampleHost.*` 已退化为薄 shim（只做 WAML 交付与自测日志）。
- **`wui::Splitter`**（`core/Controls.h`）← `SplitterWidget`：`Value` 双向，拖动写一个数，页面把 `Grid.ColumnDefinitions` 绑到同一属性即可分栏；拖动增量按窗口坐标算，避免分隔条自身移动后拖动卡死。
- **`TabView` 增强** ← `TabBarWidget`：`TabStyle` 三皮肤（`Card` 原样式 / `Segmented` 胶囊 / `Obsidian` 复刻 Jmark 标签条几何）、悬停 `×`（仅在选中/悬停时出现）、右键菜单（关闭 / 关闭其他 / 关闭右侧 / 关闭全部，批量三项是页面命令）、宽度自适应收窄 + `TrimToWidth` 标题省略。为此新增三条框架契约：`Widget::OnContextMenuRequest`、`AppWindow` 的 `WM_CONTEXTMENU` 派发、`PopupMenuItem::invoke`。
- **`wui::StatusBar`** ← `StatusBarWidget`：子项按声明顺序从左流式排布，`HorizontalAlignment="Right"` 的子项作为右组从右边缘反向打包（先给右组所需宽度，左组用剩余预算），窄窗口**先压缩左侧文字**；段宽不足时收窄而非换行（配 `TextTrimming` 自然省略）；`BorderThickness` 用 Thickness（单边发丝线），`ShowSeparators` + `SeparatorBrush` 在相邻段空隙中点画 1px 竖线，`SegmentBounds(i)` 暴露段矩形。
- **`wui::FindReplaceBar`** ← `FindBarWidget`：**构造函数里**用 `CreateWidget`/`BindWidgetType` 组合 2 个 `TextBox`（真实输入框，IME/选区/剪贴板/`EnterCommand` 全复用）、3 个 `ToggleButton`（Aa / W / .*）、5 个 `Button` 与 1 个状态 `TextBlock`；`Query`/`Replacement`/`MatchCase`/`WholeWord`/`UseRegex` 双向镜像（子控件通知经 `ISlotObserver` 中继回写，`syncing_` 断回声），`StatusText`/`StatusForeground`/`ReplaceText`/`ReplaceAllText`（可本地化）由页面驱动，`FindNext`/`FindPrevious`/`Replace`/`ReplaceAll`/`Close` 为意图命令槽（查找策略完全留在应用侧），`ShowReplace` 折叠替换行、`IsReadOnly` 只禁用替换；Esc 经输入框冒泡关闭，Enter 走 `EnterCommand` 保持焦点。**没有新增 .cpp，也没有第二套文本编辑实现**；演示在 `samples/editor`（真实查找/替换 + 命中计数 + 行号）。
- 🟡 **`wui::RichText` + `Run`** ← `SourceEditorWidget` 的**只读**一半：多 span 绘制 + 一次换行（粗体/颜色/等宽/行内代码底色）；编辑态、撤销、词法高亮仍未进框架，所以 `CodeEditor` 仍是最大缺口。
- **`wui::TextBuffer`**（`core/TextBuffer.{h,cpp}`）← `md/Buffer.h/.cpp`：4 KiB 分块、每块换行偏移 + 前缀计数，`Edit()` 只重建受影响 chunk（前后 chunk 共享 `shared_ptr`），EOF 追加走独立快路径，`TextSnapshot` 是 O(#chunks) 的指针拷贝；行索引即 `LineCount/LineStart/LineEnd/LineOf`。用例用 300 次随机编辑与参考字符串逐字节对齐，并抽查每个行首、跨 4 KiB 边界的 `Find`、UTF-8 码点导航与快照隔离。
- **`wui::ThemeRegistry`**（`core/Theme.{h,cpp}`）← `Theme`（7 套）：具名主题表，内置 Light/Dark + Paper/Mint/Neon/Bloom/Lilac/Mocha/Luxury（Luxury 为 dark，即 Jmark「曜石」，原名 Obsidian）；`Register` 覆盖同 id 条目（可换名字/配色），`SetCurrent/Cycle/Current` 提供当前主题，`AppWindow` 在未注入 `paletteProvider` 时按注册表取色，并新增 `SetThemeId(id)` 按名切换（同步 dark 标志）。`ColorFromRgb`/`PaletteFromHex` 让消费程序用旧 CSS 表的写法声明自己的主题。
- **`wui::LanguageRegistry` + `ISyntaxHighlighter`**（`core/Highlight.{h,cpp}`）← `Highlight`：词法规则保留（注释/字符串/数字/单词/调用名），语言变数据——`KeywordHighlighter` 吃一份 `KeywordSet`（关键字/类型/`#` 注释/大小写敏感），按 id 与扩展名注册（内置 cpp/java/go/python/javascript/rust/sql/json）；`HighlightState` 携带跨行块注释状态，接口按行返回 `SyntaxSpan`，因此可以只算可见行。
- **`wui::FileTreeView` + `wui::OutlineView`**（`core/Navigation.{h,cpp}`）← `SidebarWidget`：`FileTreeModel` 只展开已打开目录（扁平行表，上限 2000 行），`IFileSystem` 可注入（默认走 `std::filesystem`，测试用假目录树）；`FileTreeView` 负责 24 DIP 夹具、目录折叠箭头、悬停/选中、滚轮、键盘上下与回车、行内省略，并回报 `OnOpen`/`OnContextMenuRequest`。`OutlineView` 吃 `OutlineEntry{text, level, line}`，按层级缩进，点击回报行号。

### 5.1 按"可直接沉淀程度"分级（读码复核）

- **✅ 已沉淀**：`RowFenwick` + `RenderedWindow` → `Virtualizer`/`VariableList`（纯 std、无依赖、纯函数，是最自然的切入点，已验证）；无边框外壳 → `AppWindow`；`SplitterWidget`/`StatusBarWidget`/`FindBarWidget`/`TabBarWidget` → 控件级回流；`TextBuffer`/`Highlight`/`Theme` 三个 core 服务 + `FileTreeView`/`OutlineView` 两个导航控件。
- **🟡 部分沉淀**：`SourceEditorWidget` 的只读一半 → `RichText`；编辑态、撤销、词法高亮仍待 `CodeEditor`。
- **修好性能后再上移**：`TextBuffer` 已按此路线落地（P0-1 的 chunk 复用先修完，再整体搬进 core）；后续只剩增量正则查找与 BOM/EOL 策略。
- **解耦后可上移**：`TableData` + 五个编辑函数（去掉 `Table.cpp:6` 的 `Core.h` 依赖，并替换其中的 `wui::Utf8ToWide`（`:12` 起），修复转义管道/左对齐丢失）；Markdown 序列化保留应用侧。
- **只能部分拆分上移**：`MathRender`（`MathToDisplay` 是纯转写，但与 `PaintMath` 同头而被 `Core.h` 污染）、`Mermaid`（解析/布局思路通用，但耦合 `wui::Color`/`Utf8ToWide`，且子集过窄）。
- **不建议作为框架组件**：`Parser`/`Model`（与 Markdown 块语义和 `TextBuffer` 强绑定，但"预算式增量扫描 + 行→块映射 + revision"的**模式**值得写入 Werfs 文档）、`Demo`（应用数据）。

---

## 6. Werfs 框架能力评估

> 框架基线：**Werfs 0.14.4.0**（MIT，Windows 10/11 x64，C++20），git HEAD `464ea87`，内置 lunasvg 3.5.0 / plutovg 1.3.3。
> 模块布局：`framework/src/{core,mvvm,waml,render,platform}`；**没有独立的 controls 模块**——57 个控件 + `DataTemplate` 共 58 个注册类型，注册表在 `core/Types.cpp`（RegisterBuiltins），实现集中在 `core/Controls.h`（1628 行）与 `core/Controls.cpp`（7237 行），弹出层在 `core/Overlay.h/.cpp`。框架内**没有 `Application` 类，但已有窗口宿主**：自 2026-12 起 `platform/AppWindow.h` 提供 `wui::AppWindow`（窗口类注册、16 ms 帧泵、DPI 换算、指针/键盘/IME 分发、无边框 chrome、placement 记忆），`samples/shared/SampleHost.*` 退化为薄 shim，只负责 WAML 交付与自测日志；生产 HWND 渲染后端 `HwndPaintContext` 也已在 `framework/render`（见 6.2/6.5）。
> 很多缺口是 Werfs **明确排期延后**的（`CODE_PLAN.md:1761-1762`"撤销/重做栈由示例自己实现"、`:2237` RichEditBox 属 P2、`:2230-2236` 虚拟化/UIA 未做），因此下述"缺失"是定位选择而非纯疏漏。

### 6.1 框架已具备的能力（全量清单）

- **Widget 生命周期与失效**：失效级别仅 `AffectsMeasure|AffectsRender` 两档（`Core.h:68-69`）；`Invalidate` = SetDirtyUpwards，沿 parent 链同时置 layoutDirty_/paintDirty_（`Widget.cpp:294-303`）；未注册 flags 的槽默认双失效（`Widget.cpp:82`）；子树增删一律 AffectsMeasure（`:108-135`）；DataContext 变化失效 Measure+Render 并 RebindAll，owned（含 null）阻断继承（`:145-192`）；`LayoutChildren` 强制过滤 Collapsed（`Widget.h:150-161`）；LayoutCount/PaintCount 静态计数供剖析（`Widget.cpp:222-223`）。
- **组合路径**：`SetSlotValue/SetDataContext/AddBinding`（`Widget.h:69,88,93`）+ `CreateWidget(qualifiedTypeName)`（`Widget.cpp:554-565`）+ `ContentHost` 宿主 WAML 子页（`Controls.h:1587-1592`）——纯代码组合是一等路径（但缺布局面板，见 6.3）。
- **输入契约**：release 送按下者（防"菜单关闭瞬间误点下层"，`SampleHost.cpp:713-736`）；overlay 先收 pointer-down、`consumed` 终止、`Active()` 决定 SetCapture（`:674-687`）；点击聚焦最近 Focusable 祖先（`:689-708`）；指针捕获由宿主记录按下者，move 即使离件也送达（`:596-604,647-668`）；滚轮以行为单位、默认向父冒泡（`Widget.h:136-139`、`Widget.cpp:492-497`）；宿主以 weak Track/Lock 防控件回调中销毁（`:481,749-751,1077-1096`）。
- **IME 契约**：widget 侧 `ImeCaret/SetComposition/CommitComposition/CancelComposition`；服务侧 `ITextInputService` 三态组字 + `MoveCandidateWindow/SetCompositionEnabled`（`core/TextInput.h:12-17,44-56`）。**端到端 `WM_IME_*` 分发已于 2026-12 下沉**：`wui::ImePipeline`（`core/TextInput.h` 声明 / `platform/TextInputWin32.cpp` 实现）内含结果串优先、`WM_IME_NOTIFY` 候选窗重定位与 `ImeScope` 重入保护，样例宿主只做 4 行路由。
- **绘制抽象**：`PaintCtx` 图元全集 FillRect/FillRoundRect/StrokeRect/FillEllipse/DrawLine/DrawBitmap/DrawText/PushClip（`Core.h:259-288`）；PushTransform（矩阵栈）/PushOpacity（乘 alpha）的真实实现在 `render/D2DRender.cpp` 的 `HwndPaintContext` 与快照渲染器两条 D2D 路径上（2026-12 起宿主不再各自复制）；DrawText 支持 Left/Center/Right；Measure 缓存键 `text|fontSize|weight`。
- **MVVM**：`ObservableProperty`（Set 返回 changed、外部 Subscribe）、`PropertyTable` 可注册外来 IPropertySource、`RelayCommand(canExecute,execute)`、`ObservableList`（Add/RemoveAt/Clear，元素须 RefObject）、`BindingDesc` 四模式 + LostFocus 触发 + StringFormat + Converter + FallbackValue、绑定诊断 sink + `BindingErrorCount()`（`Mvvm.h:153-160,217-224,264-291,329-362,411-428,389-400`）。
- **WAML**：`CompileWaml` = parse+validate 一步；Style/Setter/BasedOn/Trigger/VisualState；样式为加载期展开进槽位（优先级 local>style>default，错字即编译错误），Trigger/VisualState 为运行期但基于 baseline 恢复；资源字典仅"名字→字面量"；标记扩展只有 `{Binding}` 与 `StaticResource`（`Waml.h:194-199,90-129,64-75,42-56,148-150`）；诊断带 Levenshtein 拼写建议（`Core.h:375-377`）。
- **Overlay 工厂**：`PopupMenuItem` 5 类 Kind、`MakeMenuLayer` + `PrepareMenuLayerSizing/SetMenuHoverOnOpen/RefreshMenuEnabled`、`MakeDialogLayer`（非 light-dismiss、Esc→cancel 安全语义）、`FlyoutRequest`（4 向 placement + lightDismiss）、`MakeToolTipLayer`（非交互不吞点击）（`core/Overlay.h:30-130`）；`ContentDialog` 持 ownedLayer_+retiredLayer_（自关层延迟一拍释放，`Controls.h:1622-1625`）。
- **主题**：Color 携带 token、绘制期 ResolveColor 按 palette 解析 → 换 palette + `Invalidate(AffectsRender)` 即全局换肤、brush 缓存按已解析色自然失效（`Core.h:109-111,143-150`；`SampleHost.cpp:92-109`）。
- **无头测试基建**：`RecordingPaintContext`（12 种绘制调用→稳定文本流 + OpCount，golden diff 用）、`SoftwareRasterizer`（FNV-1a Hash，CI 快照门）、`RasterPaintContext`（逐图元软件光栅，含 clip/opacity/transform 栈）、`FakeTextService`（LineHeight 1.33×、CJK 双宽、等宽 0.6em）、`D2DSnapshotRenderer`（Render/SavePng/HashPixels/VerifyPng）与 tools/{Snapshot, Interact（可驱动三级菜单）, DpiShot, ImeProbe}（`render/SoftwareRender.h:16-98`、`render/D2DRender.h:37-55`）。
- **平台服务**：`FileDialog`（filters/pickFolders/allowMultiple，未注册返回 accepted=false）、`Image`/WIC 解码（失败返 nullptr 共享 immutable bitmap、无逐出缓存）、`Resources`（Debug 松散文件/Release RT_RCDATA + `WUI_WAML_DIR` 逃生舱）、TextInput/Clipboard 工厂（`platform/FileDialog.h:21-48`、`platform/Image.h:25-43`、`platform/Resources.h:4-13`、`core/TextInput.h:44-83`）。
- **帧泵契约（`platform/AppWindowWin32.cpp`）**：16ms `SetTimer` 轮询，QPC 测 dt（clamp ≤0.1s）→ `AnimationHost::AdvanceAll(dt)` → 页面 `onFrame(dt)` → 仅 `LayoutDirty||PaintDirty` 才 InvalidateRect；动画时钟为注入式 dt（`core/Animation.h:7-12,80-85`）。多窗口时动画时钟仍是进程全局（`AdvanceAll` 为框架静态），已有注释说明。
- **DPI 分层**：框架全 DIP、`AppWindow` 负责换算（`Dip/Pixels`，`platform/AppWindowWin32.cpp`）；`WM_DPICHANGED` → `HwndPaintContext::SetDpi`（连带清缓存）+ 全树失效；初始 scale 仍用 `GetDpiForSystem` 而非 `GetDpiForWindow`，多显示器首屏可能偏差。

### 6.2 完全没有（需新增）

1. **无边框窗口宿主 / 自绘标题栏**：SampleHost 唯一样式是 `WS_OVERLAPPEDWINDOW`（`SampleHost.cpp:1026-1028`），WndProc 全 switch（`:496-854`）无 `WM_NCCALCSIZE` / `WM_NCHITTEST` / `WM_GETMINMAXINFO` / `WM_LBUTTONDBLCLK` 分支；`HostOptions` 只有 title/icon/widthDip（`SampleHost.h:55-122`）；全局单例 `AppState g` + 单一 HWND（`:44-85`）不支持多窗口；无 placement 持久化（`:1027` 用 `CW_USEDEFAULT`）。标题栏命中分区、Aero Snap、双击最大化、窗口按钮、最小尺寸、圆角都要应用自己写（`JmarkHost.cpp:705-743,631-635` 正是如此）。
   **✅ 2026-12 部分完成**：`HostOptions::borderless / titleBarHeightDip / titleBarDragTest` + `WM_NCCALCSIZE`（客户区=整窗）、`WM_NCHITTEST`（缩放边 / 拖动区 / 自绘按钮分区）、`WM_GETMINMAXINFO`（工作区最大化 + 最小尺寸）、DWM 圆角已进 `samples/shared/SampleHost.*`，示例见 `samples/showcase`。**✅ 2026-12 已升级为框架服务（P0-1）**：上述全部迁入 `wui::AppWindow`（`platform/AppWindow.h` + `AppWindowWin32.cpp`），`WindowDesc` 承载窗口属性、`AppHooks` 承载应用钩子，`SampleHost.*` 只剩 WAML 交付；同时新增 `placementPath` 记忆（文本文件、屏外矩形校验），`samples/showcase` 已启用。**仍缺**：双击等系统代管之外的手势、多显示器首屏 DPI（初始 scale 仍取 `GetDpiForSystem`）。
2. **框架级生产渲染后端**：~~生产 `HwndPaintContext` 只在 `samples/shared/SampleHost.cpp:116-277`~~ ✅ 2026-12 起在 `render/D2DRender.h`（`wui::HwndPaintContext`，含 opacity/transform 栈与 brush/format 缓存），`framework/render` 的软件 WIC 快照目标仍保留给无头工具。"框架交付布局/组合/抽象，能跑窗口的代码在示例目录里"这一根源已消除：窗口宿主与生产后端都在 `framework` 内。
3. **布局队列 / 增量布局**：失效只有两档、无脏区域、无布局队列；出帧靠宿主 WM_TIMER 轮询 `LayoutDirty||PaintDirty`（`platform/AppWindowWin32.cpp`）；`ForceLayout` 是整树 Measure+Arrange（`Widget.cpp:305-309`），基类 Measure 无 desired_ 缓存、每次递归重测全部子树（`:311-331`），且宿主每次 WM_PAINT 都 ForceLayout（`AppWindowWin32.cpp`、`JmarkHost.cpp:437-438`）——任何树都没有增量路径，每帧全量是常态。
   **✅ 2026-12 完成（Measure + Arrange 级）**：`Widget::LayoutEpoch` + 每控件 `measuredAt_/dirtiedAt_` + `MeasureCached()`，以及 `arrangedAt_/arrangedRect_` + `ArrangeCached()`；`ForceLayout` 在"约束不变且无 measure 失效"时 Measure 侧 O(1)，Arrange 侧则在矩形与 epoch 都未变时整棵子树跳过，失效后只重走受影响路径（新增两条用例分别锁定测量与排列）。**仍缺**：脏区域/局部重绘、显式布局队列（失效仍靠向上置位 + 宿主整帧判定）。
4. **大文本基础设施**：分块/rope/gap buffer、行索引、增量编辑、修订号、O(log n) 定位；`TextBox` 的 `Text` slot 是单个 `std::wstring`（`Types.cpp:264-268`，`Controls.cpp:1410-1420`），无法承载 100 MB。
5. **富文本 span / styled runs**：`DrawText` 每次调用只有单一颜色（`Core.h:284-285`），没有 glyph run、Inline/span 类，也没有逐字符着色；`RichEditBox` 被明确列为 P2；TextBlock 的 TextWrapping/TextTrimming 是控件层自行模拟（`Types.cpp:172-173`），不是 PaintCtx 契约。
   **✅ 2026-12 部分完成（只读）**：`wui::RichText` + `wui::Run` 提供多 span 段落（字重/颜色/等宽/行内代码底色、跨 span 一次换行、超长 token 按字符断行）。**仍缺**：PaintCtx 级的 `DrawTextLayout(spans, flags{Trim,Wrap})`、逐字符着色、编辑态与撤销。
6. **撤销/重做服务**：`TextBox::OnKeyDown`（`Controls.cpp:1425-1535`）无 Ctrl+Z/Y，框架内无 `UndoStack` 类型——有意的"示例自行实现"。
7. **语法高亮框架**：无 tokenizer/highlighter，无语言注册与 span 缓存（`framework/src` 搜 `Syntax|Highlight` 无命中）。
8. **Markdown / HTML / 数学解析**：第三方只有 lunasvg / plutovg；无 Markdown/HTML/公式库。
9. **流程图/图布局**：`Chart`/`ChartPlot`（`core/Chart.h`）面向数据图表与降采样，没有节点-边布局（LR/TB）、subgraph 或语义角色皮肤。
10. **完整虚拟化 + 双视口同步**：`ListBox` 仅纵向、**固定 ItemHeight**（`Controls.h:949-965` 注释明言 "a variable-height row breaks that arithmetic"）、无行复用池（`:953-954`）、无横向虚拟化、sticky 仅 AutoScroll=ToEnd（`:1055-1057`）、无跨视口锚定；`ScrollViewer` 仅单子项垂直滚动；无 Fenwick 行高索引、无 `RenderedWindow` 纯函数。
    **✅ 2026-12 完成（纵向 + 抽象层）**：`core/Virtualization.h` 抽出 `IItemExtentProvider` / `ItemWindow` / `Virtualizer`（前缀和 + 二分，`Compute` 带 overscan 语义、`MaxOffset/ClampOffset/IndexAt` 齐备，`SetExtent` 支持单行更新），`VariableList` 改为消费它；`ListBox`/`VariableList` 都加了**行复用池**（滚出视口的行只换 DataContext + 重新挂绑定，不再重建模板子树，用例以指针同一性断言）。**仍缺**：控件级横向列表（算法层与轴向无关但 `VariableList`/`ListBox` 仍只做纵向）、跨视口锚定。
11. **可扩展主题**：`ThemeKind` 仅 `{Light,Dark}`，`Token` 恰好 12 个固定语义色（`Core.h:65,112-127`）；palette 是 12 元素定长数组（`:143-150`）；无注册机制、无合并字典/主题字典（`Waml.h:64-75`）。
12. **设置/会话持久化服务**：platform 层只有 `FileDialog`、`Image`、`Resources`，无 settings/recent/draft 存储、无 placement 服务。
13. **编辑器级 IME 语义**："组字占位推开后随文字、候选窗跟随软换行"这类文档编辑器语义仍需控件重写；真实 OS 投递未被自动化验证（Werfs README 提供 `ImeProbe` 手工验证）。
14. **附件/资源目录管理**：图片落盘到 assets、CF_DIB→PNG、相对路径解析需应用自己接 Win32/WIC（Werfs 只有解码，缺编码与落盘策略）。
15. **Splitter / SplitView / StatusBar 控件**：`README.md:268` 与 `CODE_PLAN.md:1193,1241` 明确列为 P1 待做。
    **✅ 2026-12 完成（仅剩 SplitView）**：`wui::Splitter`（`Value` 双向，配合 `Grid.ColumnDefinitions` 绑定即分栏）、`wui::StatusBar`（分段状态栏，左右分组 + 收窄省略 + 可选分隔线）、`wui::FindReplaceBar`（组合式查找替换条）。**仍缺**：`SplitView`（抽屉）。
16. **无障碍 / 完整键盘导航**：`KeyTab` 定义但宿主从不消费（`Core.h:34`，SampleHost 无分支）；`TabIndex` 注册后 flags=0 且全框架无读者（`Types.cpp:235`）；`AutomationRole` 仅 TextBlock 有（`Types.cpp:169`）；无 UIA/MSAA provider、无焦点栈/roving focus。
17. **指针/键盘语义扩展**：窗口类无 `CS_DBLCLKS`，无双击、无 `WM_POINTER`/触控（`SampleHost.cpp:998`）；滚轮 `GET_WHEEL_DELTA_WPARAM/WHEEL_DELTA` 整数除丢小数 delta、1 notch 硬编码 3 行（`:639-640`）；`VirtualKey` 词汇表仅 14 个语义键（`Core.h:26-41`），A-Z/F1-12/标点控件拿不到语义枚举。
18. **线程模型 / dispatcher**：COM STA + 无锁 ObservableProperty/Event + 无封送设施（`D2DRender.cpp:34,370`；Mvvm 全层），跨线程必须宿主自行封送，框架无任何线程原语。
19. **Overlay 堆叠**：同一时间只允许一个 overlay（`Core.h:302-304`、`Widget.cpp:534-547`），子菜单画在同一层内，无法在对话框上叠 flyout。
20. **其它 WAML 限制**：`Source=` 绑定、`ElementName`/`RelativeSource`/`MultiBinding`、自定义 UserControl 标记编译均未实现；动画不能改布局属性（渲染变换不写 bounds_）。

### 6.3 已有但能力不足

| Werfs 现有 | 不足 | 证据 |
|---|---|---|
| 失效/布局系统 | 两档失效无 Arrange 级；无布局队列；`ForceLayout` 全树、Measure 不缓存 desired_，宿主每帧 WM_PAINT 都 ForceLayout | `Core.h:68-69`；`Widget.cpp:305-331`；`SampleHost.cpp:304`；`JmarkHost.cpp:437-438` |
| `PaintCtx` 真实后端 | PushOpacity/PushTransform 实现仅两条 D2D 路径；无渐变、任意路径、glyph run、逐字符色、混合模式、文本装饰；`Core.h:272-276` 注释自认"故意无 path 语言，圆环用短线段步进" | `Core.h:259-288`；`D2DRender.cpp:318-353` |
| 文本度量与位图缓存 | Measure 缓存 512 条满即**全清**（"Simple LRU-ish"）；`LineHeight` 恒 `fontSize*1.33` 不实测；`DrawBitmap` 每调用重建 D2D 位图 + 预乘拷贝（注释自认 "built per call"） | `D2DRender.cpp:75-101,226-252` |
| `ITextService` | 接口仅 Measure+LineHeight，无 run/inline object/多格式；DWrite 初始化失败静默回退 FakeTextService 度量；CreateTextFormat 用系统集合、无自定义回退链；字重仅 4 档 | `Core.h:197-208,211`；`D2DRender.cpp:71-93,81-84` |
| 帧泵 | 输入→显示延迟恒多一帧（输入消息只 InvalidateRect，下一 timer 才出帧）；无 vsync/composition、无后台节流；dt 语义只对动画成立 | `SampleHost.cpp:499,507-539` |
| 滚动模型 | paintOffset 平移机制（PaintTreeAt 临时改 bounds_ 再还原）；无跨视口锚定同步 | `Widget.h:192-219`；`Widget.cpp:346-399,416-437` |
| `ScrollViewer`/`ListBox` | 垂直、固定行高虚拟化；无水平滚动、无行复用、无锚定 | `Controls.h:753-792,949-1070` |
| `TextBox`（`Controls.h:553-651`） | 无 span / undo / tab 缩进 / 行号；单行 `wstring` 全量模型，大文档与代码高亮不可用 | `Controls.cpp:1410-1535` |
| `TabView`（`Controls.h:1211-1299`） | ✅ 2026-12 已补 hover 关闭、右键"关闭其他/右侧/全部"、宽度自适应收窄；仍缺拖拽重排/拖出成窗、多行标签 | — |
| `TreeView`（`Controls.h:1097-1183`） | 缺文件树过滤、大纲双分区、文件系统刷新 | — |
| `MakeDialogLayer`/`ContentDialog` | 已支持最多 3 按钮、Esc→cancel、模态遮罩——但 sizing 契约绑在 sample（`Overlay.cpp:785`），无法带自定义内容/主题 | `Overlay.h:83-97` |
| `ThemePalette` | 仅 Light/Dark + 12 固定 token；样式加载期、单文件、无合并字典 | `Core.h:112-150`；`Waml.h:64-75` |
| `MenuBar`/`CommandBar`/`ToolTip` | 功能较完整，但 ToolTip 无服务级延迟/放置策略 | — |
| 快照一致性 | 快照路径为软件 WIC + ALIASED 抗锯齿 + 文本灰度，窗口路径为 D2D 硬件——golden 测试只能证明"画了什么"，不能证明"像素一致" | `D2DRender.cpp:139-149` |
| 线程模型 | COM STA 单线程假设，无锁、无 dispatcher，跨线程必须宿主封送 | `D2DRender.cpp:34,370`；Mvvm 全层 |

### 6.4 工程生态缺失

- **headless 测试基建完整但未被下游使用**：Werfs 有 `RecordingPaintContext`、`RasterPaintContext`/`SoftwareRasterizer`、`FakeTextService`、`D2DSnapshotRenderer` 与 tools/{Snapshot, Interact, ImeProbe}（API 见 6.1），Jmark 一个都没接，关键纯逻辑没有自动化验证。注意快照与窗口渲染像素不保证一致（6.3），回流控件做 golden 断言时应以 `RecordingPaintContext` 的绘制调用流为主、像素哈希为辅。
- **WAML/MVVM 体系被闲置**：`ObservableProperty`/`RelayCommand`/`ObservableList`/`Binding`/Converters/StyleTrigger/VisualState/Animation 齐全，Jmark 全代码构造控件，未用 WAML 描述任何界面。
- **缺少"纯代码组合"配套**：组合路径本身存在（`CreateWidget`/`ContentHost`/slot），但缺 Dock/Split/UniformGrid 等布局面板（基类 Measure 按"取最大"堆叠，`Widget.cpp:319-328`），代码侧 DataTemplate 只有裸 `instantiate` 函数（`Widget.h:34-39`）无构造糖。Jmark 因此写了个"RootWidget 手工布局"（`Widgets.h:449-479` 注释 "Root: manual layout"）——在现有组合模型下根本用不了 `TabView`/`TreeView` 这类 slot 驱动控件，只能手绘等价物。这是计划架构与实现之间最大的结构性鸿沟，不是简单的"控件不够"。
- **缺少组件沉淀路径**：上游把 undo/富文本等明确下放给示例（`Werfs CODE_PLAN.md:1761-1762`），却没有提供"示例能力回流框架"的机制，导致每个下游应用重复造同样的控件（Jmark 即典型）。

### 6.5 Host 层：三大件停留在 samples

| 层 | 达框架质量 | 停留在 sample 质量 |
|---|---|---|
| 窗口 | 图标（`SampleHost.cpp:1004-1012`） | 无边框/标题栏命中/WM_NCCALCSIZE/WM_NCHITTEST/最小尺寸/圆角/双击最大化/placement 持久化/多窗口 |
| 渲染 | PaintCtx 抽象、软件快照/无头栅格 | 生产 HWND 后端只在 samples/shared（`:116-277`）；快照与窗口像素不一致（`D2DRender.cpp:139-149`） |
| 输入/IME | widget 侧 IME 契约、release-送按下者、防误点下层 | `WM_IME_*` 端到端 + `ImeMessageScope` 重入保护只在 sample（`:786-841,439-454`）；Tab 导航/双击/触控/滚轮精度缺失 |
| 帧泵 | dt 注入动画语义 | 16ms 轮询、无 vsync、输入后延迟一帧、无节流（`:499,507-539`） |
| 布局 | 两档失效、SetDirtyUpwards | 无布局队列、每帧全树 Measure、无 desired_ 缓存（`Widget.cpp:305-331`） |
| 主题 | token 解析 + 换 palette 即换肤 | 12 固定 Token、无注册/字典（`Core.h:112-150`） |
| 服务 | 工厂齐全 | 裸指针所有权（`SampleHost.cpp:503-504,954-956`、`Image.cpp:14`）、SampleHost 退出不清服务（Shutdown `:1077-1096`）、无 LRU、无 dispatcher |

机制性结论：**SampleHost 自己预言了漂移**——`SampleHost.h:9-13` 明示宿主代码存在多份副本、"六份副本各自漂移"的风险；第一个真实消费者（Jmark）复制 933 行宿主后立即应验：`JmarkHost.cpp:880-917` 重实现 IME START/COMPOSITION/END，但**丢了 `WM_IME_NOTIFY` 分支与完整 `ImeMessageScope` 重入保护**（仅用 `composition_` bool，`:881-882`），候选窗在候选列表变化时不会重新定位、嵌套 `ImmSet*` 崩溃风险重现。

### 6.6 消费者实证（Jmark 被迫做什么 → 暴露什么框架缺口）

| Jmark 行为 | Jmark 证据 | 暴露的框架缺口 |
|---|---|---|
| 933 行 JmarkHost 复制并裁剪 SampleHost（PaintCtx/输入分发/IME/帧泵全量重抄） | `JmarkHost.cpp:152-266,553-627,668-930,689-703` | 无框架级 Win32Host；IME 重抄后丢失 `WM_IME_NOTIFY` 与重入 scope，验证 `SampleHost.h:9-13` 的漂移预言 |
| 无边框 + 自绘标题栏 | `WS_POPUP|WS_THICKFRAME :349-350`；`WM_NCCALCSIZE :705-707`；`WM_NCHITTEST :709-729`；圆角 `DWMWA_WINDOW_CORNER_PREFERENCE :631-635`；`TitleBarWidget` `Widgets.h:27-52`；`IsCaptionPoint` `Widgets.h:464` | 宿主无 chrome/NCCALCSIZE/HITTEST 契约 |
| 窗口 placement 持久化 + 多显示器防丢失 | `JmarkHost.cpp:645-666`；`main.cpp:198-214`；`Persist.cpp:251-255,274-278,365-381` | 宿主无 placement API（SampleHost `CW_USEDEFAULT`） |
| 最小/最大化工作区修正 | `WM_GETMINMAXINFO` `JmarkHost.cpp:731-743` | SampleHost 无此分支 |
| 双击标题栏最大化 | `CS_DBLCLKS :341`；`WM_LBUTTONDBLCLK :813-824` | SampleHost 无双击（`:998` 无 CS_DBLCLKS） |
| SourceEditor/Preview/FindBar 全自绘 | `Widgets.h:82-145,151-234,267-296`；`Widgets.cpp:1110,2229,1518,2660` | TextBox 单 `wstring`（`Controls.h:553-643`）、无 span/undo/大文档虚拟化；DrawText 无 trim/wrap（`Core.h:284-285`） |
| 自研 undo/redo 逆向 op 栈 | `EditOp` `AppState.h:30-37`；DocSnapshot undo/redo `:66-67`；`AppState::undo/redo` `:111-112`；`Undo()/Redo()` `:128-129` | TextBox 无 undo |
| RenderedWindow/Fenwick 可变行高虚拟化 | `md/Layout.h:10-33`；`Widgets.h:148-150` | ListBox 虚拟化锁死固定行高（`Controls.h:959-965`） |
| 自绘 ConfirmDialog（尽管框架有 MakeDialogLayer） | `Widgets.h:302-333`；`Widgets.cpp:2688-2772`；`JmarkHost.cpp:516-526,481-491` | 对话框 sizing 契约绑在 sample（`PrepareDialogLayerSizing`，`Overlay.cpp:802`），无法带自定义内容/主题 |
| 7 套手工主题映射进 12 Token | `Theme.cpp:25-59,124-144` | Token 固定 12 个、palette 定长数组（`Core.h:112-150`） |
| 菜单/确认互斥手工管理 | `JmarkHost.cpp:469-479,512-514` | 单 overlay 槽（`Core.h:302-304`），无浮层栈 |
| 剪贴板图片落盘（WIC 编码在宿主内） | `JmarkHost.cpp:54-145` | ImageService 只有解码，无剪贴板格式探测/编码 |

---

## 7. 建议的推进顺序与框架改进点

### 7.1 框架改进点清单（P0/P1/P2）

| 编号 | 缺口 | 框架证据 | 消费者证据 | 建议 API 形态 |
|---|---|---|---|---|
| P0-1 | 无框架级 Win32Host/AppWindow，宿主全靠复制 | `SampleHost.cpp:874-1062`（RunInternal 整条） | `JmarkHost.cpp:313-415,668-930` | `wui::AppWindow::Create(WindowDesc)`：宿主下沉为 framework/platform 对象，HostOptions → WindowDesc |
| | **✅ 已完成（2026-12）** | 新增 `framework/src/platform/AppWindow.h` + `AppWindowWin32.cpp`：`WindowDesc`（标题/图标/DIP 尺寸/最小尺寸/borderless/titleBarHeightDip/titleBarDragTest/placementPath）+ `AppHooks`（paletteProvider/themeProperty/onFrame/onRootCreated/onClosing/onFilesDropped/accelerators）；窗口类、D2D target、DPI、指针/键盘/滚轮/中键/拖放/IME 分发、16 ms 帧泵、NCCALCSIZE/NCHITTEST/GETMINMAXINFO/DWM 圆角全在其中，状态由 `Impl`（pimpl）持有 + `GWLP_USERDATA` 回取，因此**不再是单例**；`Placement` 走文本文件并做屏外可见性校验 | `samples/shared/SampleHost.*` 只剩 WAML 交付与自测日志（≈250 行 → 窗口部分归零）；新增 framework 源文件仅落在 `wui_render_d2d`（与 `D2DRender.cpp` 同库），Earthvo/Vokonote 各加一行、Jmark 靠 GLOB 自动纳入，三者均零代码改动 |
| P0-2 | 框架无生产渲染后端（仅软件 WIC 快照） | `D2DRender.cpp:139-149` | `JmarkHost.cpp:152-266`（自写 D2DPaintContext） | `CreateHwndPaintContext(HWND, palette)` 入 framework/render |
| | **✅ 已完成（2026-12）** | `framework/src/render/D2DRender.h/.cpp` 新增 `wui::HwndPaintContext`：完整 `PaintCtx` 实现（含 opacity/transform 栈、圆角、椭圆、线、位图圆形裁剪、文本 + 缓存），宿主只保留 `Attach(target, dwrite)` / `SetPalette` / `SetDpi` / `ClearCaches`；`SampleHost` 的私有副本已删除 | 下游只需 `Attach(g.target, g.dwrite)`，不再复制 115 行 |
| P0-3 | IME 端到端在 sample，重抄必漂移 | `SampleHost.cpp:786-841,439-454` | `JmarkHost.cpp:880-917`（丢 WM_IME_NOTIFY/重入 scope） | 随 P0-1 下沉为 AppWindow 内建 IME 管线，widget 侧 `SetComposition` 契约不变 |
| | **✅ 已完成（2026-12，先于 P0-1）** | `platform/TextInputWin32.cpp` 新增 `wui::ImePipeline` + `IImeHost`（`core/TextInput.h`）：四段状态机、结果串优先、`WM_IME_NOTIFY` 候选窗重定位、`ImeScope` 重入保护全部随实现走；SampleHost 只剩 4 行消息路由 | 下游只实现 `IImeHost::ImeFocus()`（返回 shared_ptr，处理中可自毁），无需再抄状态机 |
| P0-4 | 虚拟化锁死固定行高 | `Controls.h:959-965` | `md/Layout.h:10-33`（Jmark 自研 Fenwick） | `IVirtualizer` + `IItemExtentProvider(HeightOf(index))`，内部 Fenwick/前缀和 |
| | **✅ 已完成（2026-12）** | `core/Virtualization.h`：`IItemExtentProvider`（`ItemExtent(index)`）+ `ItemWindow` + `Virtualizer`（前缀和、`OffsetOf/IndexAt/Compute/MaxOffset/ClampOffset/SetExtent`，`Compute` 的 overscan 以 DIP 计并定义"部分可见即保留"）；`VariableList` 已改为消费它，`ListBox`/`VariableList` 均有行复用池（复用只换 DataContext，不再重建模板） | 控件级横向列表仍未落地（`Virtualizer` 本身与轴向无关）；锚定/行尺寸缓存未做 |
| P0-5 | 每帧全树 Measure+Arrange，Measure 无缓存 | `Widget.cpp:305-331`；`SampleHost.cpp:304` | `JmarkHost.cpp:437-438` | 布局队列：仅遍历 `layoutDirty_` 子树 + desired_ 缓存（入参不变短路） |
| | **✅ 已完成（2026-12，Measure + Arrange 级）** | `Widget::LayoutEpoch` + `measuredAt_/dirtiedAt_` + `MeasureCached()`，以及 `arrangedAt_/arrangedRect_` + `ArrangeCached()`（全部容器子布局调用点已切换）：空闲帧两阶段都 O(1)，失效后只重走受影响路径；模型驱动控件用 `LayoutCacheUsable()` 兜住"模型改了但控件没失效"。三条用例锁定契约（测量、排列、虚拟列表行复用） | **仍缺**：脏区域/局部重绘与显式布局队列（失效仍是向上置位 + 宿主整帧判定） |
| P1-6 | DrawText 单 run 单色，无 trim/wrap/span | `Core.h:284-285` | `Widgets.cpp:1110,2229`（自绘富文本） | `DrawTextLayout(spans, flags{Trim,Wrap})` 或 TextLayout 对象 |
| P1-7 | TextBox 单 wstring，无 undo | `Controls.h:553-643` | `AppState.h:111-129`（自研 undo） | `IUndoStack` 注入 TextBox / `EditBuffer` 抽象（光标、选择、事务） |
| P1-8 | 窗口 chrome 契约缺失 | `SampleHost.cpp:1026` | `JmarkHost.cpp:705-743,631-635`；`Widgets.h:20-52` | `WindowChrome{borderless, captionHit, cornerPreference, minSize}` |
| | **✅ 已完成（2026-12，随 P0-1）** | `wui::AppWindow` 的 `WindowDesc{borderless, titleBarHeightDip, titleBarDragTest, minWidthDip/minHeightDip, placementPath}` 即 `WindowChrome` 的落地形态：NCCALCSIZE/NCHITTEST/GETMINMAXINFO/DWM 圆角 + placement 记忆全在框架（`samples/showcase` 为用例） | 仍无独立的 `WindowChrome` 值类型（chrome 属性与窗口属性同在一个 `WindowDesc` 里）、无多显示器首屏 DPI 修正 |
| P1-9 | 主题 12 固定 Token、无多主题字典 | `Core.h:112-150`；`Waml.h:64-75` | `Theme.cpp:25-59,124-144` | `RegisterPalette(name, palette)` + 可合并、运行期切换的 `ThemeDictionary` |
| P1-10 | TabIndex 注册无遍历、无 roving focus | `Types.cpp:235`（零读者） | `Widgets.h:267-296`（FindBar 双输入框手工切焦点） | `FocusManager::Next()/Prev()` + 宿主 WM_KEYDOWN 默认 Tab 分支 |
| P1-11 | 单 overlay 槽，无浮层栈 | `Core.h:302-304`；`Widget.cpp:534-547` | `JmarkHost.cpp:469-479,512-514` | `OverlayStack::Push/Pop(layer)`，z 序 + Esc 逐层弹出 |
| P1-12 | MVVM：List 无 Insert/Replace/Move、Property 无 changed 回调、命令需手动 Raise | `Mvvm.h:153-160,264-291,329-362` | `AppState.cpp` 全量 Set 文档（粗粒度刷新） | `ObservableList::InsertAt/Move/Replace` + `bind(changed)` + 命令变更自动通知 |
| P2-13 | 帧泵无 vsync/节流/输入即时帧 | `SampleHost.cpp:499,507-539` | `JmarkHost.cpp:689-703` | `FramePump{Timer/Vsync/InputDriven}`；输入消息末尾若 dirty 立即 InvalidateRect+UpdateWindow |
| P2-14 | 滚轮丢小数 delta、3 行硬编码 | `SampleHost.cpp:639-640` | `JmarkHost.cpp:848-849` | `OnPointerWheel` 传原始 delta；行数走 `SPI_GETWHEELSCROLLLINES` |
| P2-15 | 无双击/WM_POINTER/触控 | `SampleHost.cpp:998` | `JmarkHost.cpp:341,813-824` | 宿主加 CS_DBLCLKS → `OnDoubleTap`；远期 WM_POINTER 统一指针管线 |
| P2-16 | DrawBitmap 每调用重建位图 | `D2DRender.cpp:226-252` | `Widgets.h:221`（仅缓存解码，位图仍每帧建） | `RenderHandle CreateBitmap(Bitmap*)` + PaintCtx 按句柄绘制，后端缓存 |
| P2-17 | 文本度量缓存 512 全清 | `D2DRender.cpp:79` | `Widgets.h:174-177`（自建 LayoutCache） | 真 LRU + 按文档失效；或 `MeasureLayout(text, width)` 带宽度缓存 |
| P2-18 | 无窗口 placement 持久化 | `SampleHost.cpp:1027` | `JmarkHost.cpp:645-666`；`Persist.cpp:251-278` | `AppWindow::SavePlacement()/RestorePlacement()`（含屏外可见性校验） |
| P2-19 | 代码组合缺布局面板/代码侧 DataTemplate 糖 | `Widget.cpp:554-565`；`Widget.h:34-39` | `Widgets.h:449-479`（"Root: manual layout"） | 补 DockPanel/SplitContainer/UniformGrid + `MakeTemplate(lambda)` |
| P2-20 | 可达性：角色仅 TextBlock、无自动化树 | `Types.cpp:169,235` | （Jmark 无对应证据） | 全控件 `AutomationRole` + 最小 UIA Provider（Name/Role/Value） |

### 7.2 推进顺序

1. **修 P0 性能与正确性（应用侧）**（`Buffer::Edit` 局部 chunk 复用、Fenwick/`lineToBlock` 局部更新、去全文快照、增量查找、原子保存）——先让"大文件"叙事成立。注意与框架侧 P0-5 是**对称问题**：应用修好 Buffer/Fenwick 后，每帧全树 Measure 仍是 O(树) 常态，两处都要修。
2. **抽 `jrim_core` + 加单测/基准**——把已正确的纯内核固化，防止后续重构回退；直接接 Werfs 无头基建（`RecordingPaintContext`/`Interact` 无头驱动），golden 断言以绘制调用流为主、像素哈希为辅（快照与窗口渲染像素不保证一致，见 6.3）。
3. **拆 `AppState` 与巨型文件**——引入 ViewModel 与命令路由，降低耦合。
4. **Werfs 侧补关键扩展点**（对应 7.1 P0-1..P0-5）：`wui::AppWindow`（无边框/chrome/IME 管线/placement 下沉）、`CreateHwndPaintContext` 入框架、可变行高虚拟化（Fenwick）、布局队列 + desired_ 缓存；同时提供**纯代码（非 WAML）控件组合路径**（布局面板 + DataTemplate 糖），否则下游仍无法使用 `TabView`/`TreeView`。性能测量口径注意：帧泵输入→显示恒多一帧（`SampleHost.cpp:499,507-539`），"逐键 ≤2 ms"须单独计首键响应，不能只看帧间隔。
5. **回流控件**：✅ `Splitter` / `StatusBar` / `FindReplaceBar` 与 `TabView` 增强已落地（§5 标 ✅ 的 6 项）；**待做** `ConfirmDialog` → `MakeDialogLayer`（应用侧去重）、`TreeView` 增强（文件树/大纲）、`CodeEditor`（依赖第 4 步的 span 与撤销服务）。
6. **内核组件上移**：✅ `TextBuffer`/行索引、`ThemeRegistry`、`ISyntaxHighlighter`/`LanguageRegistry` 已进 Werfs core（§5 标 ✅）；`RowHeightIndex`/`RenderedWindow` 之前已由 `Virtualizer` 承接；剩下 `Highlight` 的词法缓存与 `CodeEditor` 的 span/撤销。

> **执行记录（2026-12）**：第 4 步已启动 —— P0-2 完成（`wui::HwndPaintContext` 入 `framework/render`）；**P0-3 完成**（`wui::ImePipeline` + `IImeHost` 入 `core/TextInput.h` / `platform/TextInputWin32.cpp`，IME 状态机连同重入保护一起下沉）；**P0-5 完成 Measure + Arrange 两级**（`LayoutEpoch`/`MeasureCached`/`ArrangeCached`，空闲帧布局两阶段 O(1)、失效后只重测/重排受影响路径，三条用例锁定）；**P0-1 完成**（`wui::AppWindow` 入 `platform/AppWindow.h` / `AppWindowWin32.cpp`：`WindowDesc` + `AppHooks` 拆分、pimpl 去单例、placement 记忆；`samples/shared/SampleHost.*` 退化为只做 WAML 交付的薄 shim，Earthvo/Vokonote/Rocpaint 的源列表各加一行 `platform/AppWindowWin32.cpp`、Jmark 靠 GLOB 自动纳入，四者应用代码零改动）；**P0-4 完成抽象层与行复用池**（`core/Virtualization.h`：`IItemExtentProvider` + `ItemWindow` + `Virtualizer`；`ListBox`/`VariableList` 复用滚出视口的行，不再重建模板）；P1-8 完成（无边框 chrome 契约 + placement）；框架版本升至 **0.22.0.0**；下一步：控件级横向列表（算法层已就绪）、脏区域/布局队列、以及 P0-4 的跨视口锚定。
>
> 本轮全量自测（`build.ps1 all` + `waml_tests` + 9 个示例 `--selftest` + `waml_probe` 门禁）暴露并修复了两个真实缺陷：
> 1. **两向写入早于解析**：虚拟化列表在首帧布局里 `PublishState` 写 `RealizedCount` 时，绑定链尚未解析（`source_` 为 null），被计入 binding error，使 `list` 示例自测长期为红。修法：`Binding::OnSlotChanged` 在写回前用 target 的 `EffectiveDataContext()` 补一次解析，仍失败才报错（`Binding.cpp`）。
> 2. **自测不可诊断**：`SELFTEST FAIL: bindings or target` 不说明是哪条绑定。修法：`SampleHost` 在 `--selftest` 下安装 `IBindingDiagnostics` sink 打印每条错误，并在结尾打印运行时错误数。
>
> 下游验收（Rocpaint / Earthvo / Vokonote / Jmark 全部重新编译）又暴露了两个宿主级缺陷，一并修复：
> 3. **白底按钮的悬停不可见**：`Button::OnPaint` 的悬停反馈只有"提亮"（`×1.08+0.02`），在 `CardBackground = #FFFFFF` 上乘法饱和成同一个值，鼠标移上去毫无变化——自绘标题栏的窗口按钮因此"没有 hover"。修法：亮面（luma > 0.85）改为轻微压暗 `×0.94`，暗面维持提亮（`core/Controls.cpp`）；实测背景 254→236。
> 4. **指针进入标题条后 hover 卡住**：无边框窗口的拖动区在 `WM_NCHITTEST` 返回 `HTCAPTION`，指针从按钮移到标题条时消息切换为 `WM_NCMOUSEMOVE`，`WM_MOUSELEAVE` 不再到达，按钮一直保持高亮。修法：`AppWindow` 在 `WM_NCMOUSEMOVE` 清空 hover 并复位 mouse tracking（消息仍转发给 `DefWindowProc`，拖动语义不变）。
> 5. **样例标题栏三个图标不等大 / 不居中**：`—`/`□`/`✕` 来自不同 Unicode 块，同一字号下墨迹实测 26×2 / 12×12 / 18×19 px，且三个墨迹中心相对按钮中心分别偏移 +1.0 / +3.75 / +0.75 DIP（后端 `DrawText` 已垂直居中段落，差的只是各字形墨迹在行盒里的位置）。修法：按实测给每个按钮单独定字号（10 / 22 / 15.5）统一尺寸、用 `Padding` 底部补偿统一中心，三个图标最终 20×1 / 20×20 / 22×20 px 且中心偏差 ≤0.25 DIP（`samples/showcase/Showcase.waml`）。
>
> 同时给 `TabView` 补上 **`TabStyle` 皮肤**（`Card` 原样式 / `Segmented` 胶囊 / `Obsidian` 选中页与内容连成一体）与**标签悬停追踪**（`OnPointerMove/OnPointerLeave` + `hoverTab_`），示例用 `samples/showcase` 底栏一个按钮循环切换，验证皮肤、悬停与 `AffectsRender` 重绘都走同一套声明式路径。
>
> **P2 回流（Werfs 侧，第 1 批）**：补齐 `TabView` 的 P1 缺口 —— 右键菜单（关闭/关闭其他/关闭右侧/关闭全部）、宽度自适应收窄 + 标题省略、悬停态 `×`。为此新增了三条**框架级契约**：`Widget::OnContextMenuRequest(local)`（刻意不叫 `OnContextMenu`：下游应用普遍已自行声明 `void OnContextMenu(const Point&)`，同名不同返回值会让它们编译失败）、`AppWindow` 的 `WM_CONTEXTMENU` 派发（从最深处命中点向上找第一个认领者，overlay 打开时不叠加第二个菜单）、`PopupMenuItem::invoke`（给没有 `ICommand` 的框架内部菜单项用，如"关闭这个标签"）。批量关闭走页面的命令（`CloseOthersCommand/CloseRightCommand/CloseAllCommand`），单个关闭仍走既有的 `CloseRequested`，安全策略留在应用侧。
>
> **P2 回流（Werfs 侧，第 2 批：`StatusBar` + `FindReplaceBar`）**：两者都写进既有 TU（`core/Controls.{h,cpp}` + `core/Types.cpp` 注册），**未新增 .cpp**——框架的构建清单有五处要同步维护，新控件若各占一个 TU，下游四套构建脚本各要改一行，代价与收益不成比例。
> - `wui::StatusBar`（`ContentModel::ManyChildren`）：只有两条布局规则——声明顺序决定左组，`HorizontalAlignment="Right"` 决定右组；右组先按需从右边缘反向分配，左组吃剩余预算，故窄窗口**先压缩左侧文字**而不是右侧计数。段宽不足时收窄（左边界固定、右侧裁掉），配 `TextTrimming` 即自然省略，永不换行。`ShowSeparators` 在相邻段空隙中点画 1px 竖线（零宽段、以及"右组声明在前"这类非单调顺序都跳过），`SegmentBounds(i)` 暴露几何。`samples/showcase` 底栏由 `Border`+`Grid` 换成它。
> - `wui::FindReplaceBar`（`ContentModel::None`）：构造函数里用 `CreateWidget`/`BindWidgetType` 组合 11 个子控件，**复用 `TextBox` 的全部编辑能力**（IME/选区/剪贴板/软换行/`EnterCommand`），没有第三套文本输入实现。输入侧 `Query/Replacement/MatchCase/WholeWord/UseRegex` 双向：子控件 `SetSlotValue` → `ISlotObserver` 中继 → 条的 slot → 绑定写回 ViewModel，`syncing_` 标志切断回声；输出侧 `StatusText`/`StatusForeground`/`ReplaceText`/`ReplaceAllText`（本地化）与五个意图命令槽（`FindNext/FindPrevious/Replace/ReplaceAll/Close`）由页面驱动，`ShowReplace` 折叠替换行、`IsReadOnly` 只禁用替换按钮。宿主只把按键交给焦点控件，因此查询框用一个私有子类把未消费的 Esc **冒泡**给条；Enter 走 `EnterCommand` 保持焦点以循环命中。
> - 验证：`build.ps1 all` → `waml_tests` **302/302**（新增 9 条：左右分组几何、收窄而非换行、分隔线数量、输入→`Query`/Enter→命令、Esc 冒泡（两个重载都覆盖）、VM↔开关双向、状态文案与只读、单行布局不越界、`TabView` 单内容子树服务所有标签）→ `waml_probe` RESOURCES OK → 9 个示例 `--selftest` 全绿 → Jmark / Vokonote / Earthvo / Rocpaint 重建通过。演示落在 **`samples/editor`**（有文档才谈得上查找）：`StatusBar` 做底栏（左路径可省略、右摘要右贴），`FindReplaceBar` 接真实查找/替换（命中计数 + 行号、上一个/下一个、替换后写回并点亮脏点），`samples/showcase` 只保留 `StatusBar`。
>
> 把演示接到 `samples/editor` 时又暴露并修掉两个真实缺陷：
> 1. **`TabView` 只有一份内容子树时，第 2 个标签起整页空白**：`Arrange` 对"非选中标签"分支也调用同一个子项的 `ArrangeCached({0,0,0,0})`，把刚摆好的共享内容又清成空矩形。修法：把"只有一个可见子项"识别为**共享内容**（`TabContentAt` 任意索引都返回它），布局时只对选中的那一份给内容区矩形，其余不碰；用例 `tabview: one content child serves every tab, not only the first` 锁定。
> 2. **`FindReplaceBar` 的 Esc 从不冒泡**：查询框只覆盖了无修饰键的 `OnKeyDown`，而宿主派发的是带 `modifiers` 的重载（`TextBox` 自己覆盖的就是它），所以真实按键路径根本到不了转发逻辑；测试直接调无修饰键版本才"绿"了。修法：覆盖带修饰键的重载（两个入口都汇入它），测试同时断言两条路径。
>
> **P2 回流（Werfs 侧，第 3 批：四个 core/控件缺口）**：按 §5 的 ⬜ 项补齐 `TextBuffer`、`Highlight`、`Theme`、`SidebarWidget` 四项，全部落在**新 TU**（`core/TextBuffer.cpp`、`Theme.cpp`、`Highlight.cpp`、`Navigation.cpp`）并同步五处构建清单（Werfs `build.ps1`/`CMakeLists.txt`、Earthvo/Vokonote `CMakeLists.txt`、Rocpaint `build.ps1`；Jmark 走 GLOB 免改）。
> - `wui::TextBuffer`：4 KiB 分块 + O(log n) 行索引 + `TextSnapshot` 共享 chunk，`Edit` 只重建受影响块；用例用 300 次随机编辑与参考字符串对拍，并覆盖行首抽查、跨块 `Find`、UTF-8 码点、快照隔离。
> - `wui::ThemeRegistry`：具名主题表 = Light/Dark + 七套 Jmark 配色；`Register` 可覆盖同 id（消费程序自带主题与名字），`AppWindow` 未注入 `paletteProvider` 时按注册表取色，并新增 `SetThemeId(id)`（同步 dark 标志）。
> - `wui::LanguageRegistry` + `ISyntaxHighlighter`：词法规则保留、语言变数据（`KeywordSet` 或自定义 highlighter，按 id/扩展名注册；内置 8 种），`HighlightState` 跨行携带块注释状态，按行返回 `SyntaxSpan`。
> - `wui::FileTreeView` + `wui::OutlineView`：`FileTreeModel`（扁平行表 + 懒展开 + 扩展名过滤 + 可注入 `IFileSystem`）与两个 24 DIP 夹具的导航控件（折叠箭头、悬停/选中、滚轮、键盘、行内省略），`OutlineView` 吃 `OutlineEntry{text, level, line}` 并回报行号。
> - 验证：`waml_tests` **311/311**（新增 9 条），`waml_probe` OK，9 个示例 `--selftest` 全绿，Jmark / Vokonote / Earthvo / Rocpaint 重建通过。
>
> **回归修复（P0-5 布局缓存 × 模型驱动根布局）**：`Widget::ArrangeCached` 之前只把 `LayoutCacheUsable()` 用在 Measure 上，于是"布局直接读模型状态"的根控件被每帧重新测量、却拿回**过期排列**——Jmark 的 `RootWidget` 正是按 `sidebarOpen/findOpen/mode/splitRatio` 摆放区域，症状是点击左侧目录开关（或打开查找条）后状态已改、界面不动。修法：`ArrangeCached` 同样尊重 `LayoutCacheUsable()`（`Widget.h:124-130` 注释里它本就是"模型状态不经过 Invalidate 时"的逃逸阀），`RootWidget` 覆写为 `false`（子控件仍走各自的排列缓存，空闲帧成本不变）；新增用例 `layout: a model-driven control is re-arranged even when the epoch is clean` 锁定契约。验证：`waml_tests` **301/301**、9 示例 `--selftest`、`waml_probe`、四下游重建通过，并用 GUI 实测目录侧栏收/开各一次。
