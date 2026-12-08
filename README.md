# Jmark

一个轻量的 Windows 桌面 Markdown 编辑器：编辑体验基于 [Vditor](https://github.com/Vanessa219/vditor)，原生能力由自研的 **TauriCPP**（C++20 + Win32 + WebView2）提供。前端资源全部内嵌进 exe，构建产物是**单文件、无 DLL 依赖、完全离线可用**的绿色应用。

界面语言为中文，自带明暗主题、即时渲染 / 所见即所得 / 分屏预览三种编辑模式。

当前版本：**1.0.3**

## 功能

### 编辑

| 能力 | 说明 |
| --- | --- |
| 三种模式 | 即时渲染（IR，默认）/ 所见即所得（WYSIWYG）/ 分屏预览（SV），工具栏与「视图」菜单都能切换，切换时保留内容与滚动位置 |
| 所见即所得 | 标题、粗体、斜体、删除线、引用、列表、任务列表、表格、链接、代码块 |
| 数学公式 | KaTeX 渲染行内 `$…$` 与独立 `$$…$$` 公式 |
| 图表 | 本地内置 **Mermaid**（流程图 / 时序图 / 甘特图等）与 **ECharts**（` ```echarts ` 代码块写 JSON），离线渲染 |
| 代码高亮 | highlight.js，支持 190+ 语言与全部内置配色，可在设置里切换代码主题 |
| 大纲 | 左侧大纲面板，按标题层级跳转 |
| 打字机模式 | 光标行始终保持在视口中央 |
| 专注模式 | `F11`，标题栏与状态栏淡出让位给正文 |
| 正文字号 / 宽度 | 设置面板里连续调节（12–24px / 600–1400px），即时生效 |
| 打字统计 | 状态栏实时显示光标行列、字数、词数、行数 |

### 文件

- **新建 / 打开 / 保存 / 另存为**：原生文件对话框（Windows 通用项对话框），`*.md` `*.markdown` `*.mdown` `*.mkd` `*.mdx` `*.txt`
- **原子写入**：先写同目录临时文件再 `MoveFileEx` 替换，写入过程中断电/崩溃不会截断原文件
- **编码兼容**：自动识别 UTF-8 / UTF-8 BOM / UTF-16 LE / UTF-16 BE，非 UTF-8 的旧文件按系统 ANSI（GBK）解码；保存时原样保留 BOM
- **换行保留**：原文件是 CRLF 就写回 CRLF，是 LF 就写回 LF
- **外部修改检测**：文件在别的程序里被改动时提示重新载入
- **拖拽打开**：把文件拖进窗口即可打开；拖入图片则转成内嵌图片插入文档
- **命令行打开**：`Jmark.exe 某篇笔记.md` 直接打开该文件
- **最近文件**：首页与「最近」菜单，最多 12 条，可一键清空
- **草稿保护**：编辑内容定时写入本机草稿，异常退出后重启可恢复（含文件名与未保存状态）

### 导出

| 格式 | 说明 |
| --- | --- |
| HTML | 自包含单文件网页，内嵌正文样式（无外部依赖），深浅主题跟随当前设置 |
| Markdown 副本 | 导出一份 `.md` 副本到任意位置 |
| 纯文本 | 剥离 Markdown 标记，保留段落结构 |
| 打印 / PDF | `Ctrl+P` 调用系统打印对话框，可直接「另存为 PDF」；打印时隐藏工具栏与状态栏 |

### 图片

工具栏的「插入图片」按钮、拖入图片、或粘贴截图，都会把图片转成 `data:` URL 内嵌进 Markdown，因此单个 `.md` 文件即可自包含地分享（单张上限 24MB）。

打开已有 `.md` 时，文档里写的相对路径图片（例如 `![打赏](Donate.jpg)` 或 `../images/a.png`）会按**当前文档所在目录**解析并通过原生桥读取显示；源码保持原样，不会被改写成 base64。HTML 导出也会一并内嵌这些图片。

## 快捷键

| 操作 | 快捷键 |
| --- | --- |
| 新建 / 打开 | `Ctrl+N` / `Ctrl+O` |
| 保存 / 另存为 | `Ctrl+S` / `Ctrl+Shift+S` |
| 查找 / 替换 | `Ctrl+F` / `Ctrl+H` |
| 粗体 / 斜体 / 删除线 | `Ctrl+B` / `Ctrl+I` / `Ctrl+D` |
| 链接 | `Ctrl+K` |
| 行内代码 / 代码块 | `Ctrl+G` / `Ctrl+U` |
| 无序 / 有序列表 | `Ctrl+L` / `Ctrl+O` |
| 任务列表 | `Ctrl+J` |
| 表格 | `Ctrl+M` |
| 标题 | `Ctrl+H` |
| 引用 / 分隔线 | `Ctrl+;` / `Ctrl+Shift+H` |
| 撤销 / 重做 | `Ctrl+Z` / `Ctrl+Y` |
| 放大 / 缩小字号 | `Ctrl+=` / `Ctrl+-`（`Ctrl+0` 重置） |
| 打字机模式 | `Ctrl+Shift+T` |
| 专注模式 | `F11` |
| 设置 | `Ctrl+,` |
| 打印 / 存为 PDF | `Ctrl+P` |
| 开发者工具 | `F12` |

## 配置与数据位置

设置、最近文档、草稿都保存在前端 `localStorage`（WebView2 按应用数据目录持久化，
重启后仍在）：

| 键 | 内容 |
| --- | --- |
| `jmark.settings.v1` | 主题、编辑模式、字号、正文宽度、自动保存等偏好 |
| `jmark.recent.v1` | 最近打开的文档（最多 12 条） |
| `jmark.draft.v1` | 未保存到文件的编辑内容，重启后可恢复 |

想恢复出厂状态：设置面板里的「恢复默认设置」，或清空应用数据。

## 配色主题

四套配色取自 [Silkit](https://gitee.com/masonwu21/Silkit) 的语义 token，定义在
`frontend/css/themes.css`：

| id | 名称 | 主色 | 风格 |
| --- | --- | --- | --- |
| `bloom` | 晨樱 Bloom | `#C2255C` 玫瑰 | 低饱和玫瑰 + 梅子墨色，时尚轻盈 |
| `lilac` | 薰衣草 Lilac | `#6A45EC` 紫罗兰 | 冷静柔和，偏理性 |
| `mocha` | 奶咖 Mocha | `#96563D` 焦糖 | 暖中性，长时间录入不刺眼 |
| `neon` | 霓虹蓝 Neon Blue | `#0A66C2` 电光蓝 | **默认**；冷白底 + 高对比，偏专业工具 |

**色板与明暗是两个独立维度**：`data-theme` 管色板，`data-appearance` 管明暗，
因此「晨樱 + 深色」这类组合也成立。

**深色只作用于两块：左侧大纲 + 底部状态栏。**
标题栏、菜单、工具栏、正文在任何模式下都保持该色板的浅色。

深色涉及的三类区域各有独立变量，彼此不共用 —— 这是关键：
如果都挂在 `--bg-sunken` 上，改一处会连带改动工具栏，无法只让两块变深。

| 变量组 | 作用域 | 深色下 |
| --- | --- | --- |
| `--sidebar-*` | 左侧大纲 | **变深** |
| `--status-*` | 底部状态栏 | **变深** |
| `--paper-*` | 正文纸张 | 保持浅色 |
| `--bg` / `--bg-titlebar` / `--bg-sunken` / `--text` … | 标题栏、菜单、工具栏 | 保持浅色 |

具体变量：

| 变量 | 作用 |
| --- | --- |
| `--sidebar-bg` / `--sidebar-line` | 大纲底色与分隔线 |
| `--sidebar-text` / `-dim` / `-faint` | 大纲三级文字（**直接取 Silkit 的 `.sidebar` 那一套**，比通用正文色更亮，避免深底发灰） |
| `--sidebar-accent` / `--sidebar-hover` | 大纲悬停与高亮 |
| `--status-bg` / `--status-line` / `--status-text` / `--status-text-strong` | 状态栏 |
| `--paper` / `--paper-text` / `--paper-muted` / `--paper-line` | 正文纸张与文字 |

配色写在 `themes.css` 的四个 `body[data-theme=...][data-appearance="dark"]`
块里，每个主题只覆盖 `--sidebar-*` 与 `--status-*` 两组 —— 不再触碰外壳变量。

> 注意 `frontend/js/editor.js` 的 `setTheme()` 始终传 `'classic'`：
> Vditor 自己的 `dark` 主题会把工具栏、正文、面板全刷深，与本设定冲突。

切换入口：视图菜单、设置面板、标题栏主题按钮（切明暗）。选择保存在
`localStorage` 的 `jmark.settings.v1`（`palette` / `appearance` 两个键）。

> 编辑器正文的排版与代码高亮仍由 Vditor 自带的 content-theme 与 highlight.js
> 主题负责，与本配色系统互不影响。

## 图标

应用图标由根目录的 `icon.png`（1024×1024）生成：

```powershell
python tools/make_icon.py          # 重新生成 src/app.ico 与前端 PNG
```

- 输出 `src/app.ico`：10 个尺寸（16/20/24/32/40/48/64/96/128/256），
  256px 用 PNG 压缩帧，48 及以下用 BMP，兼顾清晰度与兼容性
- 输出 `frontend/assets/jmark-{32,64,128,256}.png`：标题栏 logo 与关于页使用
- 小尺寸（≤40px）会额外做对比度/饱和度增强与锐化，避免渐变的细节糊成一团
- CMake 已把 `icon.png` 设为 `src/app.ico` 的依赖，改图后重新构建即会自动重生成

> 提示：`icon.png` 换成新图后直接 `build.ps1`，无需手动跑脚本。

## 启动性能

启动耗时几乎全部来自 Vditor 初始化。它默认在初始化末尾才动态注入 `<script>` 去拉
`lute.min.js`（Markdown 解析内核，约 3.6MB），等下载并解析完才置为可用。

`index.html` 里改为提前同步引入并标注固定 id：

```html
<script src="vendor/vditor/dist/js/lute/lute.min.js" id="vditorLuteScript"></script>
```

Vditor 的加载器逻辑是「该 id 已存在就直接复用」，于是原本的两段串行等待变成并行：

| 阶段 | 改前 | 改后 |
| --- | --- | --- |
| 编辑器首次 ready | 3088ms | **11ms** |

mermaid / echarts / highlight.js / KaTeX 都是**按需加载**（文档里真的出现对应图表、代码块或公式时才拉取），
不影响启动。

> 需要排查启动耗时可在控制台设 `window.__JMARK_PERF__ = true`，
> 会打印各阶段打点；默认静默。

## 交互约定

- **大纲开关**固定在工具栏最左端，开合大纲不改变其位置
- **预览区**没有设备切换条（Desktop / Tablet / Mobile），预览固定按正文宽度排版
- **确认对话框**是自绘的，标题与按钮文案按场景定制（如「退出 Jmark」的按钮是「返回 / 退出」），
  不使用浏览器原生 `confirm()` —— 那个对话框的标题取自页面域名，既不是应用名也无法修改
- **深浅切换**只影响大纲与状态栏，其余区域保持浅色

## 构建环境

- Windows 10 / 11（x64）
- Visual Studio 2022，需安装「使用 C++ 的桌面开发」工作负载
- CMake 3.20+（Visual Studio 自带的 CMake 也可以，`build.ps1` 会自动找）
- WebView2 SDK，通过 vcpkg 安装：
  ```powershell
  vcpkg install webview2:x64-windows-static --classic
  ```
  需要设置 `VCPKG_ROOT` 环境变量，或把 vcpkg 装在 `C:\vcpkg`
- Python 3（构建期用于打包前端资源；仅用标准库）

## 构建

```powershell
# 标准构建：前端资源嵌入 exe，产物为单个 Jmark.exe
powershell -ExecutionPolicy Bypass -File build.ps1

# 开发模式：不嵌入前端，构建后把 frontend/ 复制到 exe 同级目录，
# 之后只改前端无需重新编译，重启程序即可看到效果
powershell -ExecutionPolicy Bypass -File build.ps1 -DevMode

# 清理后重建 / 指定 TauriCPP 位置
powershell -ExecutionPolicy Bypass -File build.ps1 -Clean -TauriCppDir "D:/Cplusplus/TauriCPP"
```

产物：`build\Release\Jmark.exe`

> 版本号需要同步四处：`CMakeLists.txt` 的 `project(Jmark VERSION x.y.z)`、
> `src/main.cpp` 的 `JMARK_VERSION`，以及 `frontend/js/app.js` / `frontend/js/bridge.js`
> 里的 `version` 字段（后者是浏览器预览时的 mock 值）。
> 前两处通过编译宏传给 exe，运行时由 `app_info` 命令提供给「关于」窗口和帮助菜单。

## 使用

双击 `Jmark.exe` 即可运行，无需安装。WebView2 运行时随 Windows 11 / Edge 分发；Windows 10 若缺失，程序会给出安装引导。

首次启动是欢迎页，可以直接「查看示例」把一份覆盖全部语法的示例文档载入编辑器。

## 前端调试

前端是纯静态页面，可以脱离 C++ 直接在浏览器里调试：

```powershell
cd frontend
python -m http.server 8765
# 打开 http://127.0.0.1:8765/index.html
```

浏览器环境下 `js/bridge.js` 自动降级为 mock（用 localStorage 模拟文件读写、用下载代替导出），因此不改一行代码就能调 UI。

## 项目结构

```
Jmark/
├── build.ps1               # 一键构建（自动定位 VS2022 / CMake，注入 vcvars 环境）
├── CMakeLists.txt          # 构建配置：TauriCPP 静态库 + 前端资源打包 + 图标/版本信息
├── icon.png                # 图标源图（1024×1024），改动后构建会自动重生成 ico
├── tools/
│   └── make_icon.py        # 生成多分辨率 app.ico 与前端 PNG（Pillow）
├── src/
│   ├── main.cpp            # 原生桥接命令：文件读写/编码探测/原子写入/配置/图标/窗口
│   └── app.ico             # 由 icon.png 生成，勿手改
└── frontend/               # Web 前端（构建时嵌入 exe）
    ├── index.html          # 标题栏、菜单、面板、状态栏骨架
    ├── css/
    │   ├── themes.css      # 四套配色（晨樱 / 薰衣草 / 奶咖 / 霓虹蓝）
    │   └── app.css         # 应用外壳样式（布局 + 深色变量）
    ├── assets/             # 由 icon.png 生成的 PNG 图标
    ├── js/
    │   ├── bridge.js       # 原生桥 + 浏览器 mock
    │   ├── store.js        # 设置 / 最近文件 / 草稿持久化（localStorage）
    │   ├── demo.js         # 内置示例文档
    │   ├── exporter.js     # HTML / 纯文本 / 打印导出
    │   ├── editor.js       # Vditor 封装（配置、模式切换、主题、查找替换）
    │   └── app.js          # 应用装配：文档状态、文件流程、UI 交互
    └── vendor/vditor/      # Vditor 4.0.1 全量静态资源（含 lute / KaTeX / highlight.js / mermaid / echarts）
```

## 架构说明

- **文档状态在前端**：`app.js` 维护唯一的 `doc` 对象（路径、名称、编码、换行、mtime、脏标记），
  Vditor 负责 Markdown 解析与渲染，保证输入零延迟。
- **C++ 只提供系统能力**：原生文件对话框、编码探测与原子落盘、文件状态查询、图片读取并转 base64、
  导出文件写入、窗口拖拽/最大化/最小化、标题与未保存标记、原生关闭确认。
- **双向通信**：前端 `window.__tauricpp__.invoke(cmd, args)`（Promise）调用 C++ 命令；
  C++ 通过 `Bridge::Emit(event, data)` 或 `window.__tauricpp__.listen(event, cb)` 推送事件
  （例如拖拽文件的 `file-dropped`）。
- **完全离线**：Vditor 的 `cdn` 选项指向本地相对路径 `vendor/vditor`，
  因此 i18n、图标、Lute、KaTeX 字体、highlight.js 主题、Mermaid、ECharts 全部从内存虚拟文件系统加载，
  不发起任何网络请求。

### 原生桥命令

| 命令 | 作用 |
| --- | --- |
| `app_info` | 版本、Vditor 版本、启动时命令行传入的文件路径 |
| `open_file` / `open_path` | 打开文件（对话框 / 已知路径），返回解码后的文本、编码与 mtime |
| `save_file` / `save_file_as` | 保存（原子写入 / 对话框另存为） |
| `file_stat` | 查询文件是否存在、mtime、大小（用于外部修改检测） |
| `pick_image` / `read_image` | 选择或读取本地图片，返回 mime 与 base64 |
| `save_export` | 把前端生成的 HTML / 文本写入用户指定路径 |
| `window_start_drag` / `window_minimize` / `window_toggle_maximize` / `window_is_maximized` / `window_close` | 无边框窗口控制 |
| `set_title` / `set_dirty` | 更新窗口标题与未保存标记 |
| `open_url` / `reveal_in_explorer` / `clipboard_write` | 打开链接、在资源管理器中定位、写剪贴板 |
| `log_error` | 前端异常写日志（便于排障） |

## 更新日志

### v1.0.3
- 修复即时渲染 / 所见即所得正文被挤成窄条的问题：正文宽度改由 Vditor 所在的内层元素统一控制，宽窗口下两侧留白与「正文宽度」设置一致，滑块调节即时生效
- 修复打字机模式在文末残留半屏空白的问题：分屏左侧源码、即时渲染 / 所见即所得正文滚到底后不再能继续滚出一段白，光标居中行为保留
- 修复深色模式下切换编辑模式会让 Mermaid / ECharts 图表文字变成浅灰、在浅色纸张上看不清的问题；图表始终按正文纸张配色渲染
- 修复工具栏按钮悬浮提示不显示的问题；插入图片换成更醒目的实心图标
- 规整工具栏图标尺寸、垂直对齐与水平间距；撤销 / 重做换成更易辨认的半圆拐弯箭头，大纲开关换成简洁的三横线图标，展开态不再单独加边框/底色，与右侧工具栏按钮保持一致

### v1.0.2
- 打开已有 `.md` 时支持显示相对路径图片（如 `![打赏](Donate.jpg)`、`../images/a.png`、引用式图片），按文档所在目录解析并通过原生桥读取；Markdown 源码保持不变
- 即时渲染 / 所见即所得模式下相对图片也能显示（不改写 `img` 属性，避免污染源码）；HTML 导出同样内嵌这些图片

### v1.0.1
- 补全文档，明确版本与构建、配置说明

## 已知限制

- 只支持 Windows（依赖 Win32 + WebView2）
- 插入的图片以 base64 内嵌，超大图片会显著增大 `.md` 文件体积（单张上限 24MB）
- 单文件读取上限 64MB
- 不支持多标签/多窗口，一次编辑一个文档

## 许可证

本项目使用的第三方组件遵循各自许可：

- [Vditor](https://github.com/Vanessa219/vditor) — MIT
- KaTeX、highlight.js、Mermaid、ECharts — 各自 MIT / Apache-2.0 许可

详见 `frontend/vendor/vditor/LICENSE`。
