# Jmark 使用示例

> 这是一个纯本地、单文件的 Markdown 编辑器，所有功能都在本机完成，断网也能完整使用。
> 文档只保存在你选择的 .md 文件里，不会上传到任何地方。

## 一、基础语法

**粗体**、*斜体*、~~删除线~~、`行内代码`、[链接](https://www.markdownguide.org)，
还有脚注[^1]和 ==高亮== 的写法。

- 无序列表
  - 支持嵌套
    - 再嵌一层

- [X]  已完成的任务
- [ ]  待办的任务

1. 有序列表第一项
2. 第二项
3. 第三项

## 二、表格


| 功能   |     快捷键     | 说明                     |
| ------ | :------------: | ------------------------ |
| 保存   |    `Ctrl+S`    | 写回当前文件（原子写入） |
| 另存为 | `Ctrl+Shift+S` | 选择新路径               |
| 查找   |    `Ctrl+F`    | 支持区分大小写 / 全词    |
| 打印   |    `Ctrl+P`    | 可另存为 PDF             |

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

## 四、数学公式

行内公式：质能方程 $E = mc^2$，欧拉恒等式 $e^{i\pi} + 1 = 0$。

独立公式：

$$
\int_{-\infty}^{\infty} e^{-x^2}\,dx = \sqrt{\pi}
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
sequenceDiagram
  participant U as 用户
  participant E as 编辑器
  participant D as 本地文件
  U->>E: 按下 Ctrl+S
  E->>D: 写入 .md 文件
  D-->>E: 保存成功
  E-->>U: 标题栏去掉未保存标记
```

## 六、ECharts 图表

```echarts
{"title":{"text":"每月写作字数"},"tooltip":{},"xAxis":{"type":"category","data":["1月","2月","3月","4月","5月","6月"]},"yAxis":{"type":"value"},"series":[{"type":"bar","data":[820,932,1290,1330,1520,1780],"itemStyle":{"color":"#4f6ef7"}}]}
```

## 七、引用与分隔线

> 一级引用
>
>> 二级引用，可以嵌套
>>

---

## 八、图片

把本地图片拖进窗口，或用工具栏的「插入图片」按钮，图片会转成内嵌内容并写入文档，
这样单个 .md 文件就能自包含地分享。

## 九、收尾

按 `Ctrl+P` 可以打印、也可以「另存为 PDF」；「文件 → 导出 HTML」会生成一个
**自包含、带样式**的单文件网页，双击即可在浏览器里打开。

[^1]: 脚注会渲染在文末，适合写补充说明。
