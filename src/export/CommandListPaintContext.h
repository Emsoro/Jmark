// SPDX-License-Identifier: MIT
// 用于 PDF 导出的 wui::PaintCtx 后端：把绘制指令录制到 ID2D1CommandList
// （通过 ID2D1DeviceContext 的 SetTarget 切换当前录制的页）。
// 与屏幕端 D2DPaintContext（src/host/JmarkHost.cpp）保持同样的文字格式与
// 位图预乘规则，保证 PDF 与预览的文字度量、公式渲染一致。
#pragma once

#include <windows.h>

#include "Core.h"

#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// 注意：与 JmarkHost.cpp / Core.h 保持一致，不 #undef windows.h 的 DrawText 宏——
// wui::PaintCtx::DrawText 在声明时同样被展开为 DrawTextW。

namespace jrim {

class CommandListPaintContext final : public wui::PaintCtx {
public:
    CommandListPaintContext(ID2D1DeviceContext* context, IDWriteFactory* dwrite);
    ~CommandListPaintContext() override;

    void SetPalette(const wui::ThemePalette& palette) { palette_ = palette; }
    // 开始录制新的一页：释放上一页录制的位图引用（上一页已 AddPage 提交完毕）。
    void BeginPage() { pageBitmaps_.clear(); }

    void FillRect(const wui::Rect& r, const wui::Color& c) override;
    void FillRoundRect(const wui::Rect& r, float radius, const wui::Color& c) override;
    void StrokeRect(const wui::Rect& r, const wui::Color& c, float width, float radius) override;
    void FillEllipse(const wui::Rect& r, const wui::Color& c) override;
    void FillPolygon(const wui::Point* pts, size_t count, const wui::Color& c) override;
    void DrawLine(const wui::Point& a, const wui::Point& b, const wui::Color& c,
                  float width) override;
    void DrawBitmap(const wui::Bitmap* bitmap, const wui::Rect& dest,
                    const wui::Rect* clip) override;
    void DrawText(const std::wstring& text, const wui::Rect& r, const wui::Color& c,
                  float fontSize, int weight, wui::TextAlign align,
                  const std::wstring& family = L"", bool italic = false) override;
    void DrawTextSingleLine(const std::wstring& text, const wui::Rect& r, const wui::Color& c,
                            float fontSize, int weight, wui::TextAlign align,
                            const std::wstring& family = L"", bool italic = false) override;
    void PushClip(const wui::Rect& r) override;
    void PopClip() override;
    void PushOpacity(float multiplier) override;
    void PopOpacity() override;
    void PushTransform(const wui::PaintTransform& t) override;
    void PopTransform() override;

private:
    static D2D1_RECT_F R(const wui::Rect& r) {
        return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h);
    }
    wui::Color Tint(wui::Color c) const;
    ID2D1SolidColorBrush* Brush(const wui::Color& c);
    IDWriteTextFormat* Format(float fontSize, int weight, const std::wstring& family,
                              bool italic, bool noWrap);
    void DrawTextImpl(const std::wstring& text, const wui::Rect& r, const wui::Color& c,
                      float fontSize, int weight, wui::TextAlign align,
                      const std::wstring& family, bool italic, bool noWrap);

    ID2D1DeviceContext* context_ = nullptr; // 不持有所有权，生命周期由导出函数管理
    IDWriteFactory* dwrite_ = nullptr;      // 不持有所有权
    wui::ThemePalette palette_ = wui::LightPalette();
    std::map<uint32_t, Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>> brushes_;
    std::map<std::wstring, Microsoft::WRL::ComPtr<IDWriteTextFormat>> formats_;
    std::vector<float> opacities_;
    std::vector<D2D1_MATRIX_3X2_F> transforms_;
    // 当前页 DrawBitmap 创建的位图：命令列表录制时只持引用，须保活到本页提交完成。
    std::vector<Microsoft::WRL::ComPtr<ID2D1Bitmap>> pageBitmaps_;
};

} // namespace jrim
