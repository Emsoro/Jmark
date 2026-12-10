// SPDX-License-Identifier: MIT
#pragma once

#include <string>

namespace jrim {

inline const char* DemoMarkdown() {
    return R"MD(# JmarkRimix 功能演示

这是一份 **原生 C++ / Werfs** 渲染的 Markdown 文档。支持 *斜体*、~~删除线~~、`行内代码` 与 [链接](https://example.com)。

## 1. 多级标题

### 1.1 三级标题
#### 1.2 四级标题
##### 1.3 五级标题
###### 1.4 六级标题

## 2. 列表

- 一级无序列表
  - 嵌套无序列表
    - 第三层
- 另一项
  - [x] 已完成任务
  - [ ] 未完成任务

1. 有序列表第一项
2. 有序列表第二项
   1. 嵌套有序列表

> 引用块支持多行，并且可以包含 **加粗** 与 `代码`。
> 第二行引用。

## 3. 代码高亮

```cpp
#include <vector>
int main() {
    std::vector<int> xs{1, 2, 3}; // 注释
    for (int x : xs) { printf("%d\n", x); }
    return 0;
}
```

```rust
fn main() {
    let name: &str = "JmarkRimix";
    println!("hello {}", name);
}
```

## 4. 表格（鼠标悬停可增删行列）

| 功能 | 状态 | 备注 |
| :--- | :---: | ---: |
| 自绘标题栏 | 完成 | 无 WebView |
| 表格编辑 | 完成 | 增删改行列 |
| 公式渲染 | 完成 | Unicode 子集 |

## 5. 公式

行内公式 $E = mc^2$ 与 $\alpha + \beta \leq \gamma$。

块公式：

$$
\frac{a^2 + b^2}{c} = \sqrt{x} \times \sum_{i=1}^{n} i
$$

---

## 6. 即时渲染

在源码模式下输入 Markdown，预览会即时更新；分栏模式可拖动中间分隔条。
)MD";
}

} // namespace jrim
