# Jmark 导出 PDF 方案（耀金风格 · 白色背景 · 零第三方依赖）

> 目标：让 Jmark 能把当前 Markdown 文档（所见即所得的渲染结果）导出为 PDF，
> 采用固定的「耀金」配色、纯白背景，不引入任何第三方库，字体随 PDF 正确嵌入（含中文），
> 公式 / 图片 / Mermaid 保持保真。
>
> 参考实现：`tinta-4.3.0/src/print.cpp`（`exportPdfFile`）与 `src/math_render.cpp`。
> Tinta 的路线已验证可行：不写 PDF 语法、不自己嵌字体，而是把每一页录成 D2D 矢量命令列表，
> 交给 Windows 打印管线的 **"Microsoft Print to PDF"** 驱动，由驱动完成矢量页与字体嵌入（含 CJK）。
> 本方案把这条路线移植到 Jmark 的 Werfs / `wui::PaintCtx` 架构上。

---

## 一、路线选择

| 路线 | 做法 | 结果 | 代价 |
| --- | --- | --- | --- |
| **A. 系统打印管线（推荐）** | 全文档按页重放进 `ID2D1CommandList`，经 `ID2D1PrintControl` → `IPrintDocumentPackageTargetFactory("Microsoft Print to PDF")` 直接写入目标文件 | 矢量页、文字可选中、驱动嵌入字体（含中文）、零第三方、无弹窗 | 依赖 Windows 自带打印驱动；需图形会话（不能纯无头跑端到端） |
| B. 手写最小 PDF 写入器 | 自己拼 PDF 对象 / xref / 内容流 | 完全自主、可无头 | 中文需要 CIDFont + 字体子集 + ToUnicode CMap，工作量巨大，易出错 |

**选路线 A**：与用户「不依赖第三方」诉求、以及刚调研的 Tinta 实现完全一致；`d2d1 / dwrite / windowscodecs / ole32` 已在 Jmark 链接表里，只需补 `shlwapi`（`SHCreateStreamOnFileEx`），零新第三方。

**一个必须先讲清的前提**：Jmark 的绘制走 Werfs 的 `wui::PaintCtx` 抽象，屏幕后端是 `HwndPaintContext`（持有 `ID2D1HwndRenderTarget`，`../Werfs/framework/src/render/D2DRender.cpp:127-128`），并**不是** Tinta 那样直接握着 `ID2D1DeviceContext`。所以路线 A 的核心工作是给 `PaintCtx` 增加一个「打印 / 命令列表」后端，并把 `PreviewWidget` 的绘制逻辑从「只画可见窗口」改造成「可按页重放全文档」。

---

## 二、耀金配色（白色背景 · 克制版）

> 修订：初版把金色铺到了大面积底色与整套文字色阶，长时间阅读易审美疲劳。
> 现改为**中性纸面为主、金色只作点睛**：中性墨/灰占约 95% 面积，金色控制在 ≤5%，
> 且只出现在细长元素上，不做底色、不做正文墨色。

导出 PDF 固定使用一套专用配色，不跟随当前屏幕主题（用户可切到任意主题，导出的纸面始终统一）。
定义 `MakeGoldPrintPalette()` 返回 `wui::ThemePalette`，把 `Core.h:112` 的 12 个语义 `Token` 映射到「中性为主 + 金点睛」的色表；
对少数不走 `Token` 的绘制点（标题墨、标题细线、代码高亮、表格边框、引用竖条）另提供 `GoldPrintColors` 常量表，导出时统一读取。

| 语义 | 色值 | 用途 |
| --- | --- | --- |
| 页面背景 | `#FFFFFF` | 纯白纸面（用户指定） |
| 正文主墨 `TextPrimary` | `#262421` | 中性暖黑，正文用此色 |
| 标题墨 `headingInk` | `#3A2F1E` | **暗金偏黑**（H≈36°/S≈32%/L≈17%），各级标题专用；近黑但透出暗金暖调，与正文靠色相+字重拉开，不刺眼 |
| 次要文字 `TextSecondary` | `#6B6863` | 中性灰，元信息、脚注 |
| 弱化文字 `TextDisabled` | `#9A968F` | 中性浅灰，语言标签、行号、注释 |
| 强调金 `Accent` | `#B08D4B` | 低饱和古金，**仅点睛**：h1/h2 细下划线、引用左竖条、水平线 |
| 链接（深金） | `#8A6D3B` | 仅可点击文字（白底对比度 > 4.5:1） |
| 边框 / 分隔线 `CardBorder` | `#E6E3DC` | 中性浅灰，表格线、围栏、分隔线 |
| 浅底纹 `ControlFill` | `#F7F6F3` | 中性浅灰，行内代码底、引用底 |
| 代码块底 | `#F7F6F3` | 中性浅灰，不泛黄 |
| 表头底 | `#F3F1EC` | 中性浅灰，略深于代码底 |
| 代码高亮色阶 | 关键字 `#8A6D3B` / 字符串 `#5F6B52` / 注释 `#9A968F` / 数字 `#8A6D3B` | 以中性灰为主，金色只标关键字，不铺满 |

**金色使用纪律（实现时遵守）**：
- **只用**：h1/h2 标题下方细线、引用块左侧竖条、链接文字、列表小圆点等细长元素。
- **不用**：正文文字色、代码块/表头/引用/行内代码的背景色、表格边框、大面积色块。
- **标题是例外**：标题用暗金偏黑 `#3A2F1E`（近黑的低饱和暗金，属墨色而非亮金），不算金色点缀面积；它只是让标题比中性正文多一点暖金质感。
- **降饱和**：点睛金相保持 H≈40°，饱和度由 ~70% 降到 ~40%（`#C9972C` → `#B08D4B`），沉稳耐看，长文不刺眼。

> **实现定稿（与原设想调整）**：实际采用内部枚举 `Theme::GoldPrint`（追加在 `Theme` 枚举末尾，
> **不进入 `CycleTheme` 循环、不进任何菜单**，`ThemeIsDark(GoldPrint)` 为 `false`），
> 由 `MakeGoldPrintPalette()`（即 `MakeThemePalette(Theme::GoldPrint)`）映射 12 个语义 Token；
> 不走 Token 的色值收敛为 `jrim::goldprint` 内联常量（`HeadingInk`、`LinkInk`、`TableHeaderFill`）。
> 原因：`PaintBlock` / `DrawSegments` 内部直接按 `state_->theme` 分支取色（如 `SyntaxColor`、
> `CodeBlockBackground`、标题墨、h1/h2 细线），新增一个内部 Theme 分支可让导出与预览**零改动共用同一套绘制代码**，
> 只需给 GoldPrint 补对应 case。另有 `inline-code` 走中性深灰 `#6B6863`、水平线走 `CardBorder` `#E6E3DC`，进一步压低杂色。
> 导出期间由 `PrintStateScope`（RAII）临时设置 `state.theme = GoldPrint`、`mode = Preview`、`fontScale = 1.0`，
> 函数退出（含失败/提前返回）自动恢复原值；界面绘制层新增 `printing_` 开关抑制语言胶囊、「复制」按钮、选区高亮与源码展开。

---

## 三、可复用资产

### Jmark 侧
| 资产 | 位置 | 用途 |
| --- | --- | --- |
| `BlockKind` / `Block` / `Doc`、`RowFenwick::Get/Prefix` | `src/md/Model.h`、`src/md/Layout.h:10` | 全量块 + 每行高度与累计 y 偏移，是分页的依据 |
| `DrawSegments()` | `src/ui/Widgets.cpp:930` | 行内富文本绘制（粗/斜/删/代码/链接/公式/高亮），导出直接复用 |
| `PreviewWidget::OnPaint` 各 `BlockKind` 分支 | `src/ui/Widgets.cpp:4366-4632` | 标题/引用/代码/表格/列表/Mermaid/脚注的绘制逻辑 |
| `BodyFontFamily()` / `kMono` / `kBodySize` / `kA4ContentW` | `src/ui/Widgets.cpp:57-133` | 字体与基准字号、A4 列宽（820 DIP ≈ 210mm 内容宽） |
| `MathBitmap`（MicroTeX，2× 超采样）/ `GetMathBitmap` | `src/md/MathRender.h`、`src/md/MicroTexWin32.h` | 公式已是 BGRA 位图，TeX 字体以 `MTXFONT` 资源内嵌（`CMakeLists.txt:162-181`），画到 PDF 无需额外嵌字体 |
| `wui::Bitmap` + WIC | `third_party` / `windowscodecs` | 图片、Mermaid、公式位图统一经 `DrawBitmap` 录制 |
| `ShowNativeSaveDialog()` | `src/main.cpp:106-151` | 保存对话框，扩展 filters 为 `*.pdf` |

### Werfs 侧
| 资产 | 位置 | 用途 |
| --- | --- | --- |
| `PaintCtx` 纯虚接口 | `../Werfs/framework/src/core/Core.h:265-302` | 新增打印后端需实现的 9 个方法 |
| `HwndPaintContext::Impl` | `../Werfs/framework/src/render/D2DRender.cpp:127-186` | 与打印后端几乎同构（画刷/格式缓存、DrawText、DrawBitmap），可抽公共基类或直接复制改造 |

### Windows 系统 API（零第三方）
- `ID2D1Device::CreatePrintControl(wicFactory, packageTarget, nullptr, &printControl)`（`d2d1_1.h`）
- `IPrintDocumentPackageTargetFactory` / `CLSID_PrintDocumentPackageTargetFactory`（`documenttarget.h`，由 `ole32` 提供）
- `SHCreateStreamOnFileEx`（`shlwapi.h`，需补 `shlwapi.lib`）
- "Microsoft Print to PDF"：Win10 1809+ 系统自带虚拟打印机，输出流直接落目标文件，无弹窗

---

## 四、架构设计

新增独立目录 `src/export/`（**已落地实现**，配色与预览共用 Theme 分支，故无单独 GoldPrintPalette 文件）：

```
src/export/
  PdfPagination.h                 // 纯函数分页 PaginateSlices(PageSpan, contentH) -> [PageSlice]（无 D2D 依赖，单测直接覆盖）
  PdfExport.h/.cpp                // ExportPdfFile(state, filePath, options, errorOut)：D3D11→D2D Device→PrintControl 写出 PDF
  CommandListPaintContext.h/.cpp  // wui::PaintCtx 的 D2D 命令列表后端（参数/缓存与屏幕端 D2DPaintContext 对齐）
```

`PreviewWidget` 侧新增只读打印接口（`src/ui/Widgets.h`）：
- `SetPrintBounds(Rect)`：把独立创建的临时 `PreviewWidget`（不碰屏幕上的预览实例）边界设为 A4 纸宽；
- `MeasurePrintSpans(palette)`：开启 `printing_`，用 `NullPaintContext` 逐块调用 `PaintBlock` 实测高度，
  记录 `printUnits_`（文档绝对坐标 `[top, bottom)`）并返回带 `keepWithNext` / 代码行参数的 `PrintSpan`；文末脚注列表作为最后一个 span；
- `PaintPrintSlice(ctx, palette, sliceTop, sliceBottom, drawOffsetY)`：重放与当前页区间有交叠的块，文档 y 映射为
  `y - sliceTop + drawOffsetY`，跨页部分由外层裁剪截断。

### 关键改造 1：`CommandListPaintContext`（PaintCtx 的打印后端）
实现 `PaintCtx` 的全部方法，持有共享的 `ID2D1DeviceContext*`（导出方通过 `SetTarget(commandList)` 切换当前录制的页命令列表）：
- `FillRect / FillRoundRect / StrokeRect / FillEllipse / FillPolygon / DrawLine / DrawText / DrawBitmap / PushClip / PopClip`
  与 Jmark 屏幕端的 `D2DPaintContext`（`src/host/JmarkHost.cpp`）保持一致，包括 `IDWriteTextFormat` 缓存键、
  `ParagraphAlignment(CENTER)`、`noWrap`、文字右余量与位图直 alpha→预乘转换；
- `DrawText` 录制矢量文字，由打印驱动嵌入字体；`DrawBitmap` 用于 MicroTeX 公式位图与文档图片（Mermaid 本身走矢量线条/多边形/文字，导出后也是矢量）；
- brush/format 缓存跨页复用；每页 `DrawBitmap` 创建的 `ID2D1Bitmap` 记录在成员 `pageBitmaps_` 中保活，下一页开始前（上一页已 `AddPage`）由 `BeginPage()` 释放。
- **Windows 宏坑**：`windows.h` 把 `DrawText` 定义为 `DrawTextW`，`Core.h` 的 `wui::PaintCtx::DrawText` 在包含 windows.h 后被编译为 `DrawTextW`。
  本头文件须先 `#include <windows.h>` 再 `#include "Core.h"`，与 `JmarkHost.cpp` / `PdfExport.cpp` 保持一致、不要 `#undef DrawText`。

### 关键改造 2：全文档分页重放与分页算法
`PreviewWidget::OnPaint` 只为当前视口服务且混入大量交互绘制；导出改为按 `printUnits_` 全文档区间重放：
- **页几何**：A4（`pageWidth=793.70`、`pageHeight=1122.52` DIP @96dpi），`marginTop=68`、`marginBottom=62`（`PdfExportOptions` 可调），
  内容区高 `contentH ≈ 992.5` DIP；正文栏由 `TextLeft()/TextWidth()`（Preview 模式居中栏）给出左右边距，**顶部纯白留白（按用户反馈去掉页眉文件名与横线）**，页脚居中 `N / 总页数`，最后一页右下角加品牌署名 `PaintPrintColophon`（`#3A2F1E` 暗金墨圆角底章 + 内嵌骏马 logo + 「Jmark / markdown editor print」双行字，与页码同一视觉中线、右缘对齐正文右边界，`options.colophon` 可关）。
- **分页规则**（`PaginateSlices` 纯函数）：
  1. 相邻页首尾相接 `[pos, next)`，完整覆盖 `[0, docHeight)` 无遗漏、无重叠；空文档也产出 1 页空白 PDF；
  2. 优先在最后一个「起点与终点都落在本页内」的块末尾分页；低于一整页且本页已有完整块时才在块前断页；
  3. **标题防孤行（keepWithNext）**：若收页点正好紧贴页尾一个或多个标题块，且其后内容落到下一页，且标题不在页首，则把断页点回退到这组标题之前；
  4. **超高块（如整页以上长代码块）硬切吸附行间隙**：切点对齐 `u.top + S(16) + k*S(21) - 0.5`，避免把代码行从字形中间劈开；
  5. **精确按 slice 高度裁剪**：每页内容区 `PushClip` 的高度取 `min(contentH, sliceBottom - sliceTop)`，
     防止吸附行间隙导致 slice 变短时把下一块顶部多画出来造成与下一页重复。

### 数据流（已实现）
```
AppState（临时切到 GoldPrint / Preview / fontScale=1.0，RAII 恢复）
  └─ 临时 PreviewWidget 设 A4 bounds → MeasurePrintSpans 实测块高
       └─ PaginateSlices 计算各页 [sliceTop, sliceBottom)
            └─ 每页：dc->SetTarget(commandList) → BeginDraw → Clear(#FFFFFF)
                 ├─ PushClip(内容区实际 slice 高) → PaintPrintSlice 重放
                 ├─ 公式/图片：DrawBitmap；Mermaid/文字/表格/代码：矢量指令
                 ├─ PopClip → 页脚（N / 总页数；末页右下角品牌署名）
                 └─ EndDraw → commandList->Close() → AddPage → SetTarget(nullptr)
  └─ printControl->Close() → target 释放 → fileStream->Commit(STGC_DEFAULT)
  └─ 失败时不调用 Close 直接释放取消任务，并 DeleteFileW 清理残缺文件
```

### 数学公式为何「不内嵌字体」也成立
Jmark 的公式由 MicroTeX 排版、GDI+ 光栅成 2× 超采样位图，TeX 字体以 `MTXFONT` 资源内嵌进 exe（`CMakeLists.txt:162-181`），
导出时是一张 `wui::Bitmap`，经 `DrawBitmap` 录进命令列表 → 不需要在 PDF 里再嵌数学字体，且高 DPI 下清晰。
正文中文由 DWrite 以系统字体绘制，打印驱动负责把所用字体嵌入 PDF（Tinta 已验证含 CJK）。

---

## 五、接入点

- `src/ui/AppState.h:35` `Command` 枚举加 `ExportPdf`
- `src/main.cpp:732-744` 文件菜单加「导出为 PDF…」（可放在「另存为…」下方、分隔线之前）
- `src/main.cpp:326-364` `run()` 分发：`case Command::ExportPdf:` 调 `ShowNativeSaveDialog`（filter `*.pdf`）→ `ExportPdfFile(*state, path)`，失败弹 Win32 提示
- `src/main.cpp:1489` 附近可选加快捷键（如 `Ctrl+Shift+P`），与 `Demo.h` 现有文案校准
- `CMakeLists.txt`：`Jmark` 源码列表（:183-204）加 `src/export/*.cpp`；链接补 `shlwapi`；
  `JmarkTests`（:232-250）加 `GoldPrintPalette.cpp` 与配色/分页单测（无头可测的部分）
- 顺带修正 `src/md/Demo.h:44,138-139` 与实际功能不符的「打印 / 导出 HTML」文案

---

## 六、实施与验证状态

| 阶段 | 内容 | 状态 |
| --- | --- | --- |
| P0 | `Theme::GoldPrint` / `MakeGoldPrintPalette` + `CommandListPaintContext` + `ExportPdfFile` 打印管线 | ✅ 已完成 |
| P1 | `MeasurePrintSpans` / `PaintPrintSlice` 全文档测量与按页重放，打印态抑制交互装饰 | ✅ 已完成 |
| P2 | 表格/图片/公式/Mermaid/脚注全复用，中性底纹与代码高亮 + 暗金标题/金色细线点缀 | ✅ 已完成 |
| P3（部分落地） | `Ctrl+P` 快捷键（菜单/帮助卡片/示例文档同步）、页脚页码、末页右下角 logo 品牌署名（无顶部页眉文件名/横线）、标题 keepWithNext 防孤行、代码跨页行间隙吸附已做；页边距 UI 设置未做 | 部分完成 |

**已完成验证**：
- 构建：`build.ps1 -Tests` 通过（新增 `shlwapi`、`d3d11` 链接），`JmarkTests` **168/168 全绿**（新增 7 项 PDF 相关无头测试：分页连续性/随机覆盖/超大块硬切/标题防孤行与行间隙吸附/空文档兜底/耀金配色与主题循环隔离/打印区间重放与末页署名/`Ctrl+P` 快捷键分派）。
- 端到端实机导出（独立测试程序链接 Jmark 目标文件调用 `ExportPdfFile`）：
  - 含标题/表格/代码/公式/列表/引用/Mermaid/图片/脚注的长文档成功导出 **7 页 PDF（约 750 KB）**；
  - 用 Windows 内置 WinRT `PdfDocument` 渲染各页为 PNG 逐页目检：白底、顶部纯白无页眉文件名与横线、暗金偏黑标题 `#3A2F1E` + h1/h2 金色细线、链接深金下划线、代码高亮克制、公式清晰、中文正常、页脚居中页码、末页右下角骏马标与 `Jmark markdown editor print` 署名清晰对齐、跨页代码行无劈字无重影、标题不孤悬页底；
  - 状态恢复验证：预设 `theme=Dark, mode=Split, fontScale=1.5` 在导出后完全复原；非法路径（不存在盘符目录）干净失败并返回错误说明，不残留损坏文件。

**后续可选增强（未做）**：
- 用户界面可调纸张/页边距；
- 导出过程中的进度提示（当前为同步执行 + 等待光标，大文档数百页时短暂阻塞 UI 线程）。

---

## 七、风险与取舍

1. **依赖 "Microsoft Print to PDF"**：Win10 1809+ 自带，但可被系统关闭；导出前检测驱动可用性，不可用则回退提示用户用「打印 → 另存为 PDF」。
2. **需图形会话**：`ID2D1Device` / `CreatePrintControl` 需要 D2D 设备，端到端导出不能在无头 CI 跑；单测只覆盖纯计算部分。
3. **最大重构点是绘制解耦**：`PreviewWidget::OnPaint` 与滚动、选区、编辑态高度耦合，抽出可重放的 `RenderDocumentForPrint` 要小心不破坏即时编辑/选择/命中测试（`editRows_` / `LayoutWords` / `RenderedWindow` 三者必须保持一致）。建议先做只读模式导出，跑通后再考虑包含未保存编辑。
4. **公式是位图不可选中**：MicroTeX 走位图路线，PDF 中公式为高分辨率图像（可接受，与 Tinta 的 DOCX 策略一致）；正文文字是矢量可选中。
5. **视觉非像素级**：分页重排下页边距、块跨页与屏幕连续滚动必然有差异，这是矢量分页的有意取舍。
6. **改兄弟树 `../Werfs` 的权衡**：泛化 `HwndPaintContext::target` 影响面小但需要重编框架；若不想动框架，就在 `src/export/` 里独立实现 `CommandListPaintContext`（复制 `D2DRender.cpp` 的绘制代码），代价是少量重复。
