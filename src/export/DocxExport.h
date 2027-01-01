// SPDX-License-Identifier: MIT
// Jmark Word 导出：把当前 Markdown 文档按语义重建为可编辑的 .docx
// （OPC/ZIP + WordprocessingML）。与 PdfExport 的视觉管线不同，本模块完全
// 无头、零第三方依赖：
//   - 结构映射：Block/InlineSpan -> 段落/表格/列表/引用/代码样式，视觉尽量
//     贴近当前主题的预览（深色主题强制白底可读色）。
//   - 公式：LaTeX -> OMML（m:oMath，Word 原生公式编辑器格式），导出后在
//     Word 里可直接编辑；无法转换的公式降级为等宽文本。
//   - Mermaid：ParseMermaid + LayoutMermaid 的布局坐标序列化为矢量 SVG，
//     经 <asvg:svgBlip> 扩展嵌入（Word 2016+ 原生渲染，可缩放不失真）。
#pragma once

#include <memory>
#include <string>

namespace jrim {

struct AppState;

struct DocxExportOptions {
    // 目前无可调项；配色跟随当前主题（深色主题强制白底）。
};

// 同步导出当前文档为 .docx。无 UI 依赖，可在任意线程调用；
// 内部会先驱动流式解析完成，保证导出全文。成功返回 true；
// 失败返回 false 并在 errorOut（非空时）写入可读错误原因。
bool ExportDocxFile(const std::shared_ptr<AppState>& state, const std::wstring& filePath,
                    const DocxExportOptions& options = {}, std::wstring* errorOut = nullptr);

} // namespace jrim
