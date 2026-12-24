// SPDX-License-Identifier: MIT
#include "CommandListPaintContext.h"

#include <windows.h>

#include <cmath>

using Microsoft::WRL::ComPtr;

namespace jrim {

CommandListPaintContext::CommandListPaintContext(ID2D1DeviceContext* context,
                                                 IDWriteFactory* dwrite)
    : context_(context), dwrite_(dwrite) {}

CommandListPaintContext::~CommandListPaintContext() = default;

wui::Color CommandListPaintContext::Tint(wui::Color c) const {
    if (c.token != wui::Token::None) return c;
    for (float o : opacities_) c.a *= o;
    return c;
}

ID2D1SolidColorBrush* CommandListPaintContext::Brush(const wui::Color& c) {
    const uint32_t key = (static_cast<uint32_t>(c.a * 255 + 0.5f) << 24) |
                         (static_cast<uint32_t>(c.r * 255 + 0.5f) << 16) |
                         (static_cast<uint32_t>(c.g * 255 + 0.5f) << 8) |
                         (static_cast<uint32_t>(c.b * 255 + 0.5f));
    auto it = brushes_.find(key);
    if (it != brushes_.end()) return it->second.Get();
    ComPtr<ID2D1SolidColorBrush> brush;
    if (!context_ ||
        FAILED(context_->CreateSolidColorBrush(D2D1::ColorF(c.r, c.g, c.b, c.a),
                                               brush.GetAddressOf()))) {
        return nullptr;
    }
    return brushes_.emplace(key, brush).first->second.Get();
}

IDWriteTextFormat* CommandListPaintContext::Format(float fontSize, int weight,
                                                  const std::wstring& family,
                                                  bool italic, bool noWrap) {
    const std::wstring key = std::to_wstring(static_cast<int>(fontSize * 4)) + L"/" +
                             std::to_wstring(weight) + L"/" + family +
                             (italic ? L"/i" : L"/n") + (noWrap ? L"/1" : L"/0");
    auto it = formats_.find(key);
    if (it != formats_.end()) return it->second.Get();
    if (!dwrite_) return nullptr;
    ComPtr<IDWriteTextFormat> format;
    if (FAILED(dwrite_->CreateTextFormat(
            family.empty() ? L"Segoe UI" : family.c_str(), nullptr,
            static_cast<DWRITE_FONT_WEIGHT>(wui::FontWeightToDWrite(weight)),
            italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, fontSize, L"", format.GetAddressOf()))) {
        return nullptr;
    }
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (noWrap) format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    return formats_.emplace(key, format).first->second.Get();
}

void CommandListPaintContext::FillRect(const wui::Rect& r, const wui::Color& c) {
    if (auto* b = Brush(Tint(wui::ResolveColor(c, palette_)))) {
        context_->FillRectangle(R(r), b);
    }
}

void CommandListPaintContext::FillRoundRect(const wui::Rect& r, float radius,
                                            const wui::Color& c) {
    if (auto* b = Brush(Tint(wui::ResolveColor(c, palette_)))) {
        context_->FillRoundedRectangle(D2D1::RoundedRect(R(r), radius, radius), b);
    }
}

void CommandListPaintContext::StrokeRect(const wui::Rect& r, const wui::Color& c,
                                         float width, float radius) {
    if (auto* b = Brush(Tint(wui::ResolveColor(c, palette_)))) {
        context_->DrawRoundedRectangle(D2D1::RoundedRect(R(r), radius, radius), b, width);
    }
}

void CommandListPaintContext::FillEllipse(const wui::Rect& r, const wui::Color& c) {
    if (auto* b = Brush(Tint(wui::ResolveColor(c, palette_)))) {
        context_->FillEllipse(D2D1::Ellipse(
            D2D1::Point2F(r.x + r.w * 0.5f, r.y + r.h * 0.5f), r.w * 0.5f, r.h * 0.5f), b);
    }
}

void CommandListPaintContext::FillPolygon(const wui::Point* pts, size_t count,
                                          const wui::Color& c) {
    auto* b = Brush(Tint(wui::ResolveColor(c, palette_)));
    if (!b || !pts || count < 3) return;
    ComPtr<ID2D1Factory> factory;
    context_->GetFactory(factory.GetAddressOf());
    if (!factory) return;
    ComPtr<ID2D1PathGeometry> geometry;
    if (FAILED(factory->CreatePathGeometry(geometry.GetAddressOf()))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geometry->Open(sink.GetAddressOf()))) return;
    std::vector<D2D1_POINT_2F> dpts(count);
    for (size_t i = 0; i < count; ++i) dpts[i] = D2D1::Point2F(pts[i].x, pts[i].y);
    sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
    sink->BeginFigure(dpts[0], D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLines(dpts.data() + 1, static_cast<UINT32>(count - 1));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return;
    context_->FillGeometry(geometry.Get(), b);
}

void CommandListPaintContext::DrawLine(const wui::Point& a, const wui::Point& b,
                                       const wui::Color& c, float width) {
    if (auto* brush = Brush(Tint(wui::ResolveColor(c, palette_)))) {
        context_->DrawLine(D2D1::Point2F(a.x, a.y), D2D1::Point2F(b.x, b.y), brush, width);
    }
}

void CommandListPaintContext::DrawBitmap(const wui::Bitmap* bitmap, const wui::Rect& dest,
                                         const wui::Rect*) {
    if (!bitmap || !bitmap->Valid() || !context_) return;
    std::vector<uint32_t> premul(bitmap->pixels.size());
    for (size_t i = 0; i < bitmap->pixels.size(); ++i) {
        const uint32_t p = bitmap->pixels[i];
        const uint32_t a = (p >> 24) & 0xFF;
        const uint32_t r = ((p >> 16) & 0xFF) * a / 255;
        const uint32_t g = ((p >> 8) & 0xFF) * a / 255;
        const uint32_t b = (p & 0xFF) * a / 255;
        premul[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    ComPtr<ID2D1Bitmap> d2d;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(context_->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(bitmap->width), static_cast<UINT32>(bitmap->height)),
            premul.data(), static_cast<UINT32>(bitmap->width) * 4, props, d2d.GetAddressOf()))) {
        return;
    }
    context_->DrawBitmap(d2d.Get(), R(dest), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    pageBitmaps_.push_back(d2d); // 保活到本页录制完成
}

void CommandListPaintContext::DrawText(const std::wstring& text, const wui::Rect& r,
                                       const wui::Color& c, float fontSize, int weight,
                                       wui::TextAlign align, const std::wstring& family,
                                       bool italic) {
    DrawTextImpl(text, r, c, fontSize, weight, align, family, italic, false);
}

void CommandListPaintContext::DrawTextSingleLine(const std::wstring& text, const wui::Rect& r,
                                                 const wui::Color& c, float fontSize, int weight,
                                                 wui::TextAlign align,
                                                 const std::wstring& family, bool italic) {
    DrawTextImpl(text, r, c, fontSize, weight, align, family, italic, true);
}

void CommandListPaintContext::DrawTextImpl(const std::wstring& text, const wui::Rect& r,
                                           const wui::Color& c, float fontSize, int weight,
                                           wui::TextAlign align, const std::wstring& family,
                                           bool italic, bool noWrap) {
    if (!context_ || text.empty()) return;
    auto* b = Brush(Tint(wui::ResolveColor(c, palette_)));
    auto* f = Format(fontSize, weight, family, italic, noWrap);
    if (!b || !f) return;
    f->SetTextAlignment(align == wui::TextAlign::Center ? DWRITE_TEXT_ALIGNMENT_CENTER
                        : align == wui::TextAlign::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                         : DWRITE_TEXT_ALIGNMENT_LEADING);
    context_->DrawText(text.c_str(), static_cast<UINT32>(text.size()), f, R(r), b,
                       D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void CommandListPaintContext::PushClip(const wui::Rect& r) {
    context_->PushAxisAlignedClip(R(r), D2D1_ANTIALIAS_MODE_ALIASED);
}

void CommandListPaintContext::PopClip() {
    context_->PopAxisAlignedClip();
}

void CommandListPaintContext::PushOpacity(float multiplier) { opacities_.push_back(multiplier); }

void CommandListPaintContext::PopOpacity() {
    if (!opacities_.empty()) opacities_.pop_back();
}

void CommandListPaintContext::PushTransform(const wui::PaintTransform& t) {
    D2D1_MATRIX_3X2_F current{};
    context_->GetTransform(&current);
    transforms_.push_back(current);
    const D2D1_POINT_2F pivot = D2D1::Point2F(t.pivot.x, t.pivot.y);
    const D2D1_MATRIX_3X2_F local =
        D2D1::Matrix3x2F::Scale(t.scaleX, t.scaleY, pivot) *
        D2D1::Matrix3x2F::Rotation(t.rotation, pivot) *
        D2D1::Matrix3x2F::Translation(t.translate.x, t.translate.y);
    context_->SetTransform(current * local);
}

void CommandListPaintContext::PopTransform() {
    if (transforms_.empty()) return;
    context_->SetTransform(transforms_.back());
    transforms_.pop_back();
}

} // namespace jrim
