// SPDX-License-Identifier: MIT
// Jmark PDF 导出：复用预览渲染代码，录制 Direct2D CommandList 后经系统
// 「Microsoft Print to PDF」打印管线生成带内嵌字体的矢量 PDF，零第三方依赖。
#pragma once

#include <memory>
#include <string>

namespace jrim {

struct AppState;

struct PdfExportOptions {
    // A4 @ 96 DPI (DIP)
    float pageWidth = 793.7008f;
    float pageHeight = 1122.5197f;
    float marginTop = 68.0f;     // 约 18mm（顶部纯白留白，无页眉文件名与横线）
    float marginBottom = 62.0f;  // 约 16.4mm，页码与末页右下角署名位于其下
    bool headerFooter = true;    // 页脚居中页码（顶部页眉不绘制）
    bool colophon = true;        // 最后一页右下角打 Jmark logo + Jmark markdown editor print 署名
};

// 同步导出当前文档为白底「耀金」配色 PDF。调用方须在 UI（STA）线程执行；
// 导出期间临时切换 AppState 的 theme/mode/fontScale，返回前无论成败均恢复。
// 成功返回 true；失败返回 false 并在 errorOut（非空时）写入可读错误原因。
bool ExportPdfFile(const std::shared_ptr<AppState>& state, const std::wstring& filePath,
                   const PdfExportOptions& options = {}, std::wstring* errorOut = nullptr);

} // namespace jrim
