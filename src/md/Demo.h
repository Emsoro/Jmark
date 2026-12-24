// SPDX-License-Identifier: MIT
#pragma once

#include <string>

namespace jrim {

inline const char* DemoMarkdown() {
    return R"MD(# Jmark 使用示例

> 这是一个纯本地、单文件的 Markdown 编辑器，所有功能都在本机完成，断网也能完整使用。
> 文档只保存在你选择的 .md 文件里，不会上传到任何地方。

## 一、基础语法

**粗体**、*斜体*、~~删除线~~、`行内代码`、[链接](https://www.markdownguide.org)，
还有脚注[^1]和 ==高亮== 的写法。

### 三级标题
#### 四级标题
##### 五级标题
###### 六级标题

- 无序列表
  - 支持嵌套
    - 再嵌一层

- [x] 已完成的任务
- [ ] 待办的任务

1. 有序列表第一项
   1. 嵌套有序列表
   2. 再嵌一层
2. 第二项
3. 第三项

## 二、表格

| 功能   |     快捷键     | 说明                     |
| ------ | :------------: | -----------------------: |
| 保存   |    `Ctrl+S`    | 写回当前文件（原子写入） |
| 另存为 | `Ctrl+Shift+S` | 选择新路径               |
| 查找   |    `Ctrl+F`    | 支持区分大小写 / 全词    |
| 导出 PDF |    `Ctrl+P`     | 白底耀金配色、内嵌字体矢量导出 |

## 三、代码块

```cpp
#include <vector>
#include <numeric>

// 计算平均值
double Average(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    return std::accumulate(v.begin(), v.end(), 0.0) / v.size();
}
```

```js
// 数组去重并排序
function unique(arr) {
  return [...new Set(arr)].sort((a, b) => a - b);
}

console.log(unique([3, 1, 2, 3, 1]));  // [1, 2, 3]
```

```rust
fn main() {
    let name = "Jmark";
    println!("hello {}", name);
}
```

## 四、数学公式

公式由 MicroTeX 排版，下面按基础、中等、复杂三组展示常见 LaTeX 语法。

**基础**：行内 $E = mc^2$、$a^2 + b^2 = c^2$、$\alpha + \beta = \gamma$；独立成块：

$$
\frac{1}{2} + \sqrt{x} = y_1^2, \quad \alpha \leq \beta \neq \gamma
$$

**中等**：行内 $\frac{a+b}{c}$、$\sqrt{x^2+y^2}$、$\lim_{x \to 0} \frac{\sin x}{x} = 1$；求和、积分与连乘：

$$
\sum_{i=1}^{n} i^2 = \frac{n(n+1)(2n+1)}{6}, \qquad \int_{0}^{\infty} e^{-x^2}\,dx = \frac{\sqrt{\pi}}{2}
$$

**复杂**：自适应定界符 $\left( \frac{a}{b} \right)^{m/n}$、$\prod_{k=1}^{n} k = n!$、$\forall x \in \mathbb{R},\ \exists y > x$；矩阵、分段与多行对齐：

$$
\begin{pmatrix} a & b \\ c & d \end{pmatrix} \cdot \begin{bmatrix} 1 & 0 \\ 0 & 1 \end{bmatrix} = \begin{vmatrix} a & b \\ c & d \end{vmatrix}
$$

$$
f(x) = \begin{cases} x^2 & x \geq 0 \\ -x & x < 0 \end{cases}
$$

$$
\begin{aligned} a &= b + c + d \\ e &= f - g - h \\ m &= n + p + q \end{aligned}
$$

## 五、Mermaid 流程图

```mermaid
graph LR
  A[开始] --> B{有未保存修改?}
  B -- 是 --> C[弹出确认]
  B -- 否 --> D[直接关闭]
  C --> E[保存并退出]
  C --> F[放弃修改]
```

```mermaid
graph TB
  A[编辑文档] --> B{按下 Ctrl+S?}
  B -- 是 --> C[写回当前 .md]
  C --> D[清除未保存标记]
  B -- 否 --> E[继续编辑]
```

## 六、引用与分隔线

> 一级引用，支持多行
> 可以包含 **加粗** 与 `代码`。
>> 二级引用，可以嵌套

---

## 七、图片

可以直接把截图或剪贴板里的图片按 `Ctrl+V` 贴进文档，或在编辑区右键选择「插入图片…」选取本地图片，也支持把图片文件直接拖进窗口。图片会保存为文档同目录 `assets/` 下的附件并在文档中插入引用，方便随文档一起分享。

## 八、收尾

按 `Ctrl+P` 或选择菜单「文件 → 导出为 PDF…」即可把当前文档导出为**白底耀金配色**的 PDF，
标题为暗金偏黑墨色，链接、页眉细线与少量点缀保持克制金调，字体由系统内嵌、跨设备阅读不变形。

[^1]: 脚注会渲染在文末，适合写补充说明。
)MD";
}

} // namespace jrim
