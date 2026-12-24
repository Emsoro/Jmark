# Jmark 导出 DOCX 方案（把 Markdown 渲染后的页面导出为 Word 文档）

> 目标：让 Jmark 能把当前 Markdown 文档（所见即所得的渲染结果）导出为可编辑的 `.docx`，视觉尽量贴近 Jmark 预览。
>
> 参考对象：`D:\Work\CPlusPlus\PentPDF` 的 DOCX 后端。需先澄清一个前提：**PentPDF 里没有「导出 docx」功能**，它是只读的 OOXML 解析 / 重排渲染器（`OOXML → Block/Ch → FlowPage → 绘制/打印`），明确不做编辑、保存往返与导出（`DOCX_FIDELITY_CHECKLIST.md:244`）；全仓库唯一生成 `.docx` 的是测试夹具脚本 `tools/make_docx_fixtures.py`（`python-docx`）。因此本文参考的是它的 **OOXML 结构模型、样式级联、断行/避头尾、WIC 图片、ZIP 读取** 等知识，而非导出实现；反过来，导出的 docx 还能用 PentPDF 打开做兼容性验证。

---

## 一、目标与路线选择

「把 Markdown 渲染后的页面导出」有两种语义，必须先定：

| 路线 | 做法 | 结果 | 代价 |
| --- | --- | --- | --- |
| **A. 语义重建（推荐）** | 从 `AppState::doc.blocks` + `ParseInline` 遍历全量块，映射到 WordprocessingML 原生元素（标题/段落/表格/列表/图片…），套用 Jmark 主题的字号/颜色/底纹 | 可编辑、可选中文字、体积小、在 Word 里排版稳健，视觉接近预览 | 需新写块→OOXML 映射，非像素级一致 |
| B. 视觉复刻 | 把 `PreviewWidget::OnPaint` 全文档录制成绘制命令流，再翻译成 OOXML 定位图形，或整页截图嵌图 | 与预览所见一致 | `PreviewWidget` 的 `LayoutWords`/`TableGeom`/`EditRow` 全为 `private`，`DrawSegments` 在匿名命名空间；仅绘制可见行（`RenderedWindow`）；定位排版在 Word 里脆弱；不可编辑 |

Jmark 现状（截至 2.4.5）：**没有持久化 AST、没有渲染树输出、没有任何导出功能**；但解析层、行内解析器、表格解析、公式位图、主题配色、WIC PNG 编码均现成可无头复用。故选 **路线 A**：导出「语义 + 主题样式」的可编辑 docx，视觉尽量贴近预览而非像素级克隆。这与 PentPDF 的定位（`DOCX_PLAN.md:5` 重排阅读、不追求版式克隆）思路一致。

---

## 二、可复用资产清单

### Jmark 侧

| 资产 | 位置 | 用途 |
| --- | --- | --- |
| `BlockKind` / `Block` / `Doc` | `src/md/Model.h` | `AppState::doc.blocks` 是全量块（无可见窗口限制） |
| `ParseInline()` → `InlineSpan` | `src/md/Inline.h` | 纯函数，粗/斜/删/代码/链接/高亮/公式 flags + `dest`，导出「行内 AST」 |
| `TableData` / `ParseTable` | `src/md/Table.h` | 表格行列/对齐/单元格文本 |
| `HighlightLine()` → `TokKind` | `src/md/Highlight.h` | 代码块着色 token |
| `RenderMathBitmap()` / `GetMathBitmap()` | `src/md/MicroTexWin32.h`、`src/md/MathRender.h` | `MathBitmap`（已 2× 超采样的透明位图） |
| `ParseMermaid` / `LayoutMermaid` → `MermaidGraph` | `src/md/Mermaid.h` | 含布局坐标的 Mermaid 图 |
| `EncodeDibToPng()` | `src/host/JmarkHost.cpp:111-178` | 现成的 WIC PNG 编码范例（`32bppBGRA` → PNG） |
| `MakeThemePalette(Theme)` / `HeadingFontSize()` | `src/ui/Theme.cpp`、`src/ui/Widgets.cpp:524-530` | 7 套主题配色、`kBodySize=16`、`kMonoSize=15`、`kA4ContentW=820` |
| `tinyxml2` | `third_party/tinyxml2/` | 已编入 exe、include 已 PUBLIC 暴露，可用于 XML 打印/转义 |
| `windowscodecs` | `CMakeLists.txt:63` | 已链接，WIC 解码/编码 |

### PentPDF 侧（知识 / 校验参考，非直接拷代码）

| 资产 | 位置 | 参考价值 |
| --- | --- | --- |
| `DocxStyle.cpp`、`DocxModel.h` | `../PentPDF/backends/docx/` | OOXML 样式级联、段落/字符属性、主题色映射模型 |
| `DOCX_PLAN.md:131-149` | `../PentPDF/` | OOXML → 渲染映射表，可反向作为「渲染 → OOXML」对照清单 |
| `ZipArchive.cpp` | `../PentPDF/core/` | 只读 ZIP 解析（导出测试时可用来自检生成的包） |
| `build.ps1` | `../PentPDF/` | pugixml + zlib + WIC 的静态链接组织方式 |

---

## 三、架构设计

新增独立目录 `src/export/`（不与 `PreviewWidget` 耦合，无头可测）：

```
src/export/
  DocxExport.h/.cpp     // 入口：Export(const DocxExportOptions&) -> bool，块遍历 + OOXML 生成
  OoxmlWriter.h/.cpp    // 最小 OPC 部件生成（[Content_Types].xml / _rels / styles.xml / document.xml / numbering.xml / media）
  ZipWriter.h/.cpp      // 最小 store(不压缩) ZIP 写入：CRC32 + local header + central directory + EOCD
  ImageEncode.h/.cpp    // wui::Bitmap(BGRA) -> PNG 字节（复用 EncodeDibToPng 的 WIC 流程）
```

**为什么自己写 store ZIP**：docx 是 OPC/ZIP 包，但**不要求压缩**。用 `method=0`（store）自己写 CRC32 + 头表约 150 行，零新依赖、零第三方 DLL，符合「单 exe」基线，也避开引入 zlib/miniz 或 WinRT `ZipFile`（COM/WinRT 依赖）。XML 用 `tinyxml2` 或直接固定模板 + 转义函数（WordprocessingML 结构固定，模板更可控）。

**数据流**：

```
AppState::doc.blocks（全量）
  └─ 逐块遍历（按 BlockKind 分派）
       ├─ 行内：ParseInline(block 正文) -> InlineSpan[] -> w:r + w:rPr
       ├─ 图片/公式/Mermaid -> PNG 字节 -> word/media/imageN.png + <w:drawing>
       └─ 块属性（标题级别/列表序号/引用层级/语言/对齐）-> w:pPr / w:tblPr
  └─ OoxmlWriter 装配各部件 -> ZipWriter 打包 -> 目标 .docx
```

生成的 OPC 部件：

| 部件 | 内容 |
| --- | --- |
| `[Content_Types].xml` | 各 part 的 content type 与 `.png` / `.xml` / `.rels` 默认扩展 |
| `_rels/.rels` | 指向 `word/document.xml` 的 officeDocument 关系 |
| `word/document.xml` | 正文块（主体） |
| `word/_rels/document.xml.rels` | `styles` / `numbering` / `media/imageN.png` 关系（有图片时生成） |
| `word/styles.xml` | `Normal` / `Heading1..6` / `CodeBlock` / `Quote` 样式定义 |
| `word/numbering.xml` | 项目符号与十进制编号（有列表时生成） |
| `word/media/imageN.png` | 图片 / 公式 / Mermaid 的 PNG |

---

## 四、块 → OOXML 映射表

| Jmark `BlockKind` | docx 输出 | 关键映射 |
| --- | --- | --- |
| `Heading` (1–6) | `w:p` + `w:pStyle HeadingN` | `HeadingFontSize(level)` → `w:sz`（half-point = pt×2），SemiBold，`w:outlineLvl`，标题下分隔线 |
| `Paragraph` | `w:p` + `w:r` | `ParseInline` flags → `w:b`/`w:i`/`w:strike`/`w:highlight`/`w:color`/`w:u`；软换行 → `w:br`；连续段落合并 |
| `Bullet` / `Ordered` | `w:p` + `w:numPr` | `numbering.xml` 定义项目符号/十进制；`level` → `w:ilvl`，`ordinal` → `w:startOverride` |
| `Task` | `w:p` + 缩进 | 前缀 `☐`/`☑`，`taskDone` 时正文加 `w:strike` + 灰字 |
| `Quote` | `w:p` + `w:pBdr left` + 缩进 | 按 `level` 叠左边框与缩进，次要文字色 |
| `Code` | `w:p` + `w:shd` 底纹 + Consolas | `HighlightLine` 的 `TokKind` → 每 token 一个带 `w:color` 的 `w:r`，保留等宽与缩进 |
| `Table` | `w:tbl` + `w:tr`/`w:tc` | `TableData` 的 `align` → `w:jc`，`colW` → `w:tcW`；单元格内走 `ParseInline`；表头 `w:tblHeader` |
| `Math` / 行内 `$…$` | `<w:drawing>` 内联 PNG | `MathBitmap::bitmap` → WIC PNG → media；保真度最高，不转 OMML（会丢 `\textcolor` 等） |
| `Mermaid` | `<w:drawing>` 内联 PNG | `ParseMermaid`+`LayoutMermaid` 后用**新建的 D2D/WIC 离屏 `PaintCtx`** 高 DPI 光栅化 `PaintMermaid` → PNG |
| 图片 `![alt](src)` | `<w:drawing>` 内联 PNG | `LoadPreviewImage`（相对路径基于 `state_->filePath` 父目录）→ `wui::Bitmap(BGRA)` → WIC PNG |
| `HorizontalRule` | `w:p` + `w:pBdr bottom` | 单线 |
| `Footnote` | 文末 `w:p` 列表 | 正文 `[n]`（上标 `w:vertAlign superscript`），按 `footnoteNumbers_` 顺序输出定义 |
| `DetailsSummary` / `DetailsTag` | 摘要行加粗 + 内容平铺 | docx 无原生折叠，展开态输出 |
| `LinkDef` | 不输出 | 仅作引用表 |

样式/主题：`styles.xml` 定义 `Normal` + `Heading1..6` + `CodeBlock` + `Quote`，颜色字号取自 `MakeThemePalette`，使 docx 打开后接近 Jmark 当前主题（导出时跟随当前主题）。页面 `w:sectPr` 用 A4 + 常规页边距。

---

## 五、接入点

- `src/ui/AppState.h:35` `Command` 枚举加 `ExportDocx`
- `src/main.cpp:732-744` 文件菜单加「导出为 DOCX…」，`main.cpp:326-364` `run()` 分发，`main.cpp:1489` 可选快捷键
- 复用 `ShowNativeSaveDialog()`（`main.cpp:106-151`）扩展 filters 为 `*.docx`
- `CMakeLists.txt` 的 `Jmark`（:183-204）与 `JmarkTests`（:232-250）源码列表加入 `src/export/*.cpp`；**导出模块不链接 `main.cpp`/Win32 宿主**，可进无头测试

---

## 六、分阶段实施

| 阶段 | 内容 | 产出 |
| --- | --- | --- |
| P0 | `ZipWriter` + `OoxmlWriter` 骨架 + 标题/段落/行内样式/列表/引用/代码块/水平线 + 菜单接入 | 可导出纯文本类 docx，无头测试通过 |
| P1 | `Table` + 图片（`wui::Bitmap` → WIC PNG → `word/media` + rels） | 完整图文表格 |
| P2 | 公式位图 + 主题配色/底纹/字号映射 + 脚注 | 视觉贴近预览 |
| P3 | Mermaid 离屏 D2D/WIC 光栅化 + `<details>` | 全语法覆盖 |
| P4（可选） | `numbering.xml` 多级编号、页眉页脚、目录域 | 增强 |

**测试**：`tests/Tests.cpp` 增加无头用例，用 `FakeTextService` + 构造 `AppState::doc` 导出到内存 buffer，自检 ZIP 结构（用 `ZipReader` 或自解析）+ `tinyxml2` 断言标题/段落/表格/图片与转义正确；可用 **PentPDF 打开导出的 docx** 做真实兼容性验证（其 `--selftest` 与 `docx_oracle` 也是现成参照）。

---

## 七、主要风险与取舍

1. **无 zip 库** → 自写 store ZIP（可行、约 150 行，但需仔细处理 CRC32/偏移/UTF-8 文件名）。
2. **Mermaid 光栅化** 是唯一需要新增渲染后端（离屏 D2D/WIC `PaintCtx`）的点；`RasterPaintContext` 不支持文字/抗锯齿，画质差，不建议直接用。
3. **视觉非像素级一致**：语义路线下表格列宽、折行由 Word 重排，与 Jmark 预览会有差异；这是有意取舍（换来可编辑与稳健）。
4. **`Demo.h:44,138-139` 的「导出 HTML / 打印 PDF」文案与实际功能不符**，做导出功能时应一并校准。
5. 复用 `EncodeDibToPng` 需注意它当前面向 `ID2D1Bitmap`/DIB，导出路径要改成直接吃 `wui::Bitmap::pixels`（BGRA 字节序）。
