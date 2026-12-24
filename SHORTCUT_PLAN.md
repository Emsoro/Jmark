# Jmark 快捷键调整方案 v2（承接 Typora / Obsidian / Inkora 习惯）

> 相比 v1 的核心调整：**新增“视图 / 模式切换”层**，以 `Ctrl+E` 作为主切换预览键，兼容 Typora 的 `Ctrl+/`（源代码模式）与 `Ctrl+Alt+\`（分栏预览），并补充 Inkora 视图/文件菜单里的切换键；同时解除 `Ctrl+K` 与 `Ctrl+K V` 的冲突，把 `Ctrl+K` 还给超链接。
>
> **已定稿（用户确认）**：`Ctrl+Shift+V` 保留用于切换预览（兼容 VSCode）；`Ctrl+E`、`Ctrl+/`、`Ctrl+Alt+\` 按推荐方案执行。
>
> 键位均为 Windows/Linux。来源：Typora 官方 Shortcut Keys、Obsidian 默认快捷键、MarkText Windows 键位、MarkFlowy 文档、VSCode 默认键位、以及用户提供的 Inkora 菜单截图（段落/格式两张 + 视图/文件两张）。Inkora 自述“快捷键照着 Typora 抄的”，故行内与视图层与 Typora 高度一致。

---

## 一、Jmark 现状（截至 2.4.1）

只有**通用编辑 + 查找 + 视图切换**，Markdown 格式与块插入快捷键仍为空白：

| 分类 | 快捷键 | 行为 |
| --- | --- | --- |
| 文件 | `Ctrl+N` / `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S` | 新建 / 打开 / 保存 / 另存为 |
| 历史 | `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z` | 撤销 / 重做 |
| 剪贴板 | `Ctrl+A/C/X/V` | 全选 / 复制 / 剪切 / 粘贴 |
| 查找 | `Ctrl+F`、`F3` / `Shift+F3` | 查找替换标记栏 / 下一个 / 上一个 |
| 视图 | `Ctrl+Shift+V` | 预览 ↔ 源码（VSCode 风格） |
| 视图 | `Ctrl+K` 然后 `V` | 分栏 ↔ 源码（chord，`Esc` 取消） |
| 输入框 | `Tab`、`↑/↓`、`Enter`、`Esc`、`Ctrl+A/C/X/V` | 查找/替换/标记栏内编辑 |
| 其他 | `Ctrl+滚轮`；标题栏分屏按钮循环三态；右键插入 | 缩放 / 模式循环 / 菜单插入 |

问题：**`Ctrl+K V` 占了 `Ctrl+K` 前缀，导致无法用行业通用的 `Ctrl+K` 做超链接；三个模式没有各自独立的直达键。**

---

## 二、视图 / 模式切换对照（本次重点）

先把两张 Inkora 截图中的“切换类”快捷键逐项转录，再与 Typora / Obsidian / VSCode 对照：

| 功能 | Inkora（截图，对齐 Typora） | Obsidian | VSCode | Jmark 现有 | Jmark 是否承接 |
| --- | --- | --- | --- | --- | --- |
| **切换预览 / 阅读视图** | —（Typora 无此键） | **`Ctrl+E`** 编辑↔阅读 | — | — | ✅ 新增 `Ctrl+E`（用户指定） |
| **源代码模式** | **`Ctrl+/`** | — | — | — | ✅ 新增 `Ctrl+/`（Typora 兼容） |
| **分栏预览** | **`Ctrl+Alt+\`** | — | `Ctrl+K V` 侧边预览 | `Ctrl+K V` | ✅ 改为 `Ctrl+Alt+\`（Typora/Inkora 兼容） |
| 预览切换（VSCode 别名） | — | — | `Ctrl+Shift+V` | `Ctrl+Shift+V` | 🔶 保留为别名 |
| 显示/隐藏侧边栏 | `Ctrl+Shift+L` | — | `Ctrl+B` | 无 | ✅ 新增 `Ctrl+Shift+L` |
| 大纲侧栏 | `Ctrl+Shift+1` | `Ctrl+Shift+1` 切标签组 | — | 侧栏有大纲页 | ✅ 新增 `Ctrl+Shift+1` |
| 文档列表侧栏 | `Ctrl+Shift+2` | — | — | 无（标签栏相近） | ⏸ P2 |
| 文件树侧栏 | `Ctrl+Shift+3` | — | `Ctrl+Shift+E` 资源管理器 | 侧栏有目录树 | ✅ 新增 `Ctrl+Shift+3` |
| 反向链接侧栏 | `Ctrl+Shift+4` | — | — | 无 | ⏸ P2 |
| 在文件夹中查找 | `Ctrl+Shift+F` | `Ctrl+Shift+F` 全库搜索 | `Ctrl+Shift+F` 全局搜索 | 无 | ⏸ P2 |
| 命令面板 | `Ctrl+Shift+P` | `Ctrl+P` | `Ctrl+Shift+P` | 无 | ⏸ P2 |
| 快速打开 | `Ctrl+Shift+O` | `Ctrl+O` 快速切换 | `Ctrl+P` | 无 | ⏸ P2 |
| 重开关闭的文件 | `Ctrl+Shift+T` | `Ctrl+Shift+T` | `Ctrl+Shift+T` | 无 | ⏸ P2 |
| 专注模式 | `F8` | — | `Ctrl+K Z` Zen | 无 | ⏸ P2（未实现不占键） |
| 打字机模式 | `F9` | — | — | 无 | ⏸ P2 |
| 禅模式 | `Ctrl+Shift+Enter` | — | — | 无 | ⏸ P2 |
| 演示模式 | `F5` | — | — | 无 | ⏸ P2 |
| 思维导图 | `Ctrl+Alt+M` | — | — | 无（有 Mermaid） | ⏸ P2 |

> 截图里“折叠/展开所有代码块”“字数统计”“显示状态栏”“悬浮大纲”等无默认快捷键；“新建 `Ctrl+N`、新建窗口 `Ctrl+Shift+N`、打开 `Ctrl+O`、打开文件夹、快速打开 `Ctrl+Shift+O`、保存 `Ctrl+S`、另存为 `Ctrl+Shift+S`、自动保存”等文件键与 Jmark 现有键基本一致。

---

## 三、调整后的模式切换方案（核心）

Jmark 有三种模式：`源码 Source` / `即时或预览 Preview` / `分栏 Split`。调整后每个模式都有直达键，且各承接一类用户习惯：

| 快捷键 | 行为（建议语义） | 承接 | 级别 |
| --- | --- | --- | --- |
| **`Ctrl+E`** | **切换预览 / 源码**：当前在 `Preview` 则回 `Source`（或上一次非预览模式）；当前在 `Source`/`Split` 则进入 `Preview` | **Obsidian**（编辑↔阅读）、MarkText | P0 |
| **`Ctrl+/`** | **源代码模式**：切到 `Source`；已在 `Source` 则切回上一次预览模式（Typora 的 toggle 语义） | **Typora / Inkora** | P0 |
| **`Ctrl+Alt+\`** | **分栏预览**：切到 `Split`；已在 `Split` 则切回 `Source`（Typora 的 toggle 语义） | **Typora / Inkora** | P0 |
| `Ctrl+Shift+V` | 预览 ↔ 源码，等同 `Ctrl+E` 的别名 | **VSCode（已定稿，长期保留）** | P0 保留 |
| 标题栏分屏按钮 | 源码 → 即时 → 分栏三态循环 | Jmark 现有交互 | 不变 |
| ~~`Ctrl+K V`~~ | **移除**，由 `Ctrl+Alt+\` 取代 | 腾出 `Ctrl+K` 给超链接 | 迁移 |

三模式可达性一览：

| 从 ↓ 按 ↓ | `Ctrl+E` | `Ctrl+/` | `Ctrl+Alt+\` |
| --- | --- | --- | --- |
| Source | → Preview | → （上一次预览，或回 Preview） | → Split |
| Preview | → Source | → Source | → Split |
| Split | → Preview | → Source | → （回 Source / 上一次模式） |

**为什么这样安排：**
- Obsidian 用户按 `Ctrl+E` 即可在“看渲染”与“改源码”间来回，无需记两个键。
- Typora / Inkora 用户按 `Ctrl+/` 进源码、按 `Ctrl+Alt+\` 开分栏，与肌肉记忆完全一致。
- `Ctrl+K` 彻底释放给超链接（Typora / Obsidian / Inkora / 旧版 MarkText 全员一致），`Ctrl+K V` 用 `Ctrl+Alt+\` 平替，功能不丢。
- `Ctrl+Shift+V` **长期保留**作为预览切换键（兼容 VSCode，已定稿）；因此 Jmark 不绑定 Typora/Inkora/Obsidian/MarkText 的“`Ctrl+Shift+V` 粘贴纯文本”，将来若需要纯文本粘贴改用其它键（如 `Ctrl+Alt+V`）。

---

## 四、行内格式与块级（沿用 v1，与 Typora/Inkora 对齐）

Inkora 的行内键与 Typora 一致，块级用统一的 `Ctrl+Alt+字母`；这套与第三节的 `Ctrl+Alt+\` 分栏同属一个 `Ctrl+Alt` 家族，记忆成本低。

### 行内格式（P0）

| 快捷键 | 功能 | 对齐依据 |
| --- | --- | --- |
| `Ctrl+B` | 加粗 | Typora / Obsidian / MarkText / Inkora |
| `Ctrl+I` | 斜体 | 同上 |
| `` Ctrl+` `` | 行内代码 | MarkText / Inkora |
| `` Ctrl+Shift+` `` | 删除线 | Inkora（避免 `Ctrl+D` 与 VSCode 选词冲突） |
| `Ctrl+Shift+H` | 高亮 `==…==` | MarkText / Inkora |
| `Ctrl+M` | 行内公式 `$…$` | Inkora |
| **`Ctrl+K`** | 超链接 | Typora / Obsidian / Inkora / 旧版 MarkText（已解锁） |
| `Ctrl+Shift+I` | 插入图片 | Typora / MarkText / Inkora |
| `Ctrl+\` | 清除样式（P1，需先实现“去 Markdown 标记”） | Typora / Inkora |
| `Ctrl+U` | 暂不绑定（Jmark 尚不支持下划线语法） | 留待支持 `<u>` / 扩展 |

### 标题与块级（P0）

| 快捷键 | 功能 | 理由 |
| --- | --- | --- |
| `Ctrl+1…6` | 一级…六级标题 | Typora / Inkora |
| `Ctrl+0` | 转普通段落 | Typora / Inkora |
| `Ctrl+=` / `Ctrl+-` | 提升 / 降低标题级别 | Typora / Inkora / MarkText |
| `Ctrl+Alt+T` | 插入表格 | Inkora |
| `Ctrl+Alt+C` | 插入代码块 | Inkora |
| `Ctrl+Alt+B` | 插入公式块 | Inkora |
| `Ctrl+Alt+Q` | 插入引用 | Inkora |
| `Ctrl+Alt+O` | 有序列表 | Inkora |
| `Ctrl+Alt+U` | 无序列表 | Inkora |
| `Ctrl+Alt+X` | 任务列表 | Inkora / MarkText |
| `Ctrl+]` / `Ctrl+[` | 增加 / 减少缩进 | Typora / Inkora / VSCode |
| `Ctrl+Alt+M`（可选，P1） | 插入 Mermaid/图表 | Jmark 支持 Mermaid，给一个 mnemonic（注意与 Inkora“思维导图”语义不同） |

### 侧栏 / 侧栏页切换（补充 Inkora 切换键，P1）

| 快捷键 | 功能 | 说明 |
| --- | --- | --- |
| `Ctrl+Shift+L` | 显示 / 隐藏侧边栏 | Typora / Inkora，Jmark 已有 sidebar |
| `Ctrl+Shift+1` | 打开侧栏并切到“大纲”页 | Obsidian 同键切标签组，语义接近 |
| `Ctrl+Shift+3` | 打开侧栏并切到“文件树”页 | Typora / Inkora 文件树 |

---

## 五、查找栏增强（P1）

| 快捷键 | 功能 |
| --- | --- |
| `Ctrl+H` | 直接打开查找栏“替换”页签（Typora / VSCode；当前空闲） |
| `Shift+Enter`（查找框内） | 上一个命中（现有 `↑` 保留） |
| `Ctrl+B` 等格式键 | 查找框聚焦时不触发文档格式化，避免在输入框按 Ctrl+B 改正文 |

---

## 六、保留不变与冲突取舍

### 保留不变

`Ctrl+N/O/S/Shift+S`、`Ctrl+Z`、`Ctrl+Y`/`Ctrl+Shift+Z`、`Ctrl+A/C/X/V`、`Ctrl+F`、`F3`/`Shift+F3`、`Ctrl+Shift+V`（预览别名）、查找框内 `Tab`/`↑/↓`/`Enter`/`Esc`。

### 冲突与决策表

| 冲突组合 | 决策 | 理由 |
| --- | --- | --- |
| `Ctrl+K` 超链接 vs `Ctrl+K V` 分栏 | **`Ctrl+K` 给超链接，分栏改 `Ctrl+Alt+\`，移除 `Ctrl+K V`** | `ShortcutTable` 当前“完整绑定优先于 chord 前缀”，两者不可共存；超链接是更高频、更跨编辑器通用的键 |
| `Ctrl+E` 切换预览 vs Typora「选中相同格式」 | **`Ctrl+E` 给切换预览** | 用户指定承接 Obsidian；Jmark 无“选中相同格式”功能，不冲突 |
| `Ctrl+/` 源代码模式 | 新增，与现有源码编辑无冲突 | `SourceEditorWidget::OnKeyDown` 未绑定 `Ctrl+/`，未知 Ctrl 键交由全局快捷键 |
| `Ctrl+Shift+V` 预览切换 vs Typora「粘贴纯文本」 | **`Ctrl+Shift+V` 长期留给预览切换（兼容 VSCode）** | 用户已定稿；纯文本粘贴若需要另择他键，不占用此键 |
| `Ctrl+Alt+*` 系列 | 采用，中文 Windows 可用 | 注意 AltGr 布局与输入法，未来可在设置页支持自定义 |

---

## 七、优先级与实现提醒

- **P0（首批）**：`Ctrl+E` / `Ctrl+/` / `Ctrl+Alt+\` 三模式切换 + 移除 `Ctrl+K V`；行内 `Ctrl+B/I/`、删除线、高亮、`Ctrl+M`、`Ctrl+K`、`Ctrl+Shift+I`；标题 `Ctrl+1…6`/`Ctrl+0`/`Ctrl+=`/`Ctrl+-`；块级 `Ctrl+Alt+T/C/B/Q/O/U/X`；`Ctrl+H` 替换页签。
- **P1**：`Ctrl+\` 清除样式、`Ctrl+]`/`Ctrl+[` 缩进、`Ctrl+Shift+L` 侧边栏、`Ctrl+Shift+1/3` 侧栏页、查找框 `Shift+Enter`、`Ctrl+Alt+M` Mermaid。
- **P2（未实现语法/功能，不占键）**：`Ctrl+U` 下划线、上标/下标/注释/文字颜色/提示块（Callout）、命令面板 `Ctrl+Shift+P`、快速打开 `Ctrl+Shift+O`、重开关闭标签 `Ctrl+Shift+T`、全库搜索 `Ctrl+Shift+F`、`F8/F9/F5/Ctrl+Shift+Enter` 专注/打字机/演示/禅模式、思维导图 `Ctrl+Alt+M`。

实现层面：
1. 三模式切换抽成一个 `AppState::SetMode` / 模式切换命令，记录“上一次非预览模式”，保证 `Ctrl+E`、`Ctrl+/`、`Ctrl+Alt+\` 的 toggle 语义一致。
2. 格式化动作抽成统一的 `AppState` 命令（包标记/切块前缀），走 `EditAt` 保留撤销栈与选区，使源码/即时/分栏三模式行为一致。
3. 按键分发顺序是“焦点控件先 `OnKeyDown`，再全局快捷键”；`FindBarWidget`、帮助卡片等获得焦点时，模式与格式快捷键要正确让位，避免在输入框按 `Ctrl+E`/`Ctrl+B` 误切模式或改正文。
4. 同步更新：帮助卡片（`HelpLayer`）、README 快捷键表、`tests/Tests.cpp` 中快捷键相关用例。

---

## 八、已定稿

1. `Ctrl+E`：Obsidian 风格的 **Source ↔ Preview 来回切换**（在 `Split` 时按 `Ctrl+E` 进入 `Preview`）。
2. `Ctrl+/`、`Ctrl+Alt+\`：**Typora toggle 语义**——切到源代码模式 / 分栏预览；已在目标模式时切回上一次模式。
3. `Ctrl+Shift+V`：**长期保留用于切换预览**（兼容 VSCode），不让给“粘贴纯文本”；后者如将来需要另择他键。
