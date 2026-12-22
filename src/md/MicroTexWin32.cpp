// SPDX-License-Identifier: MIT
// GDI+ implementation of the MicroTeX platform interfaces (tex::Font,
// tex::TextLayout, tex::Graphics2D), plus the rasterizer that turns a parsed
// formula into a wui::Bitmap. Adapted from MicroTeX's own platform/gdi_win
// backend, with two robustness fixes: the private font collections outlive the
// FontFamily handles taken from them, and derived fonts share family ownership
// instead of both deleting it.
#include "MicroTexWin32.h"

#include <windows.h>
// WIN32_LEAN_AND_MEAN leaves the COM stream interfaces out of <windows.h>, and
// gdiplus.h declares members taking IStream* -- pull them in first.
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#include "graphic/graphic.h"
#include "latex.h"
#include "render.h"

namespace {

void EnsureGdiplus() {
    static std::once_flag once;
    std::call_once(once, [] {
        Gdiplus::GdiplusStartupInput input;
        ULONG_PTR token = 0;
        Gdiplus::GdiplusStartup(&token, &input, nullptr);
    });
}

// Looks up an embedded TeX font compiled into the executable as a resource of
// type "MTXFONT". The resource name is the font's res-root-relative path with
// slashes flattened to underscores and upper-cased (e.g.
// "FONTS_BASE_CMMI10.TTF"). Font::create hands us a path built from RES_BASE +
// "/" + that relative path, so we take everything from "fonts/" onward and
// normalise it. The returned pointer stays valid for the process lifetime (it
// points into the mapped exe image), which is what AddMemoryFont requires.
bool LoadEmbeddedFont(const std::string& file, const void** data, DWORD* size) {
    const size_t pos = file.rfind("fonts/");
    if (pos == std::string::npos) return false;
    std::string rel = file.substr(pos);
    // Resource names are flattened path identifiers (slashes -> underscores)
    // and upper-cased by the resource compiler; match that exactly.
    for (char& ch : rel) {
        if (ch == '\\' || ch == '/') ch = '_';
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    const std::wstring name = wui::Utf8ToWide(rel);
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC found = FindResourceW(module, name.c_str(), L"MTXFONT");
    if (!found) return false;
    HGLOBAL loaded = LoadResource(module, found);
    if (!loaded) return false;
    const void* ptr = LockResource(loaded);
    const DWORD bytes = SizeofResource(module, found);
    if (!ptr || bytes == 0) return false;
    *data = ptr;
    *size = bytes;
    return true;
}

} // namespace

namespace tex {

// ---------------------------------------------------------------------------
// Font
// ---------------------------------------------------------------------------
namespace {

// Font families handed out by GenericSerif()/GenericSansSerif() are static
// process-wide objects that must not be deleted.
using FamilyPtr = std::shared_ptr<Gdiplus::FontFamily>;

FamilyPtr BorrowFamily(const Gdiplus::FontFamily* f) {
    return FamilyPtr(const_cast<Gdiplus::FontFamily*>(f), [](Gdiplus::FontFamily*) {});
}

void KeepCollection(const std::shared_ptr<Gdiplus::PrivateFontCollection>& c) {
    static std::mutex mutex;
    static std::vector<std::shared_ptr<Gdiplus::PrivateFontCollection>> keep;
    std::lock_guard<std::mutex> lock(mutex);
    keep.push_back(c);
}

} // namespace

class Font_win32 : public Font {
public:
    int _style = Gdiplus::FontStyleRegular;
    sptr<Gdiplus::Font> _typeface;
    FamilyPtr _family;
    float _size = 0.0f;

    Font_win32() = default;

    Font_win32(const std::string& name, int style, float size) {
        EnsureGdiplus();
        _size = size;
        if (name == "Serif") {
            _family = BorrowFamily(Gdiplus::FontFamily::GenericSerif());
        } else if (name == "SansSerif") {
            _family = BorrowFamily(Gdiplus::FontFamily::GenericSansSerif());
        } else {
            const std::wstring wname = utf82wide(name);
            auto* family = new Gdiplus::FontFamily(wname.c_str());
            if (family->GetLastStatus() != Gdiplus::Ok) {
                delete family;
                _family = BorrowFamily(Gdiplus::FontFamily::GenericSerif());
            } else {
                _family = FamilyPtr(family);
            }
        }
        int s = ConvertStyle(style);
        if (s < 0 || !_family->IsStyleAvailable(s)) s = Gdiplus::FontStyleRegular;
        _style = s;
        _typeface = sptr<Gdiplus::Font>(
            new Gdiplus::Font(_family.get(), _size, _style, Gdiplus::UnitPixel));
    }

    Font_win32(const std::string& file, float size) {
        EnsureGdiplus();
        _size = size;
        // The collection must stay alive as long as any family taken from it
        // is used. Fonts come from embedded MTXFONT resources (single-file
        // executable), never from a companion res/ directory on disk.
        const void* data = nullptr;
        DWORD bytes = 0;
        if (!LoadEmbeddedFont(file, &data, &bytes)) {
            throw ex_invalid_state("cannot load embedded font " + file);
        }
        auto collection = std::make_shared<Gdiplus::PrivateFontCollection>();
        if (collection->AddMemoryFont(data, static_cast<INT>(bytes)) != Gdiplus::Ok) {
            throw ex_invalid_state("cannot load embedded font " + file);
        }
        Gdiplus::FontFamily* ff = new Gdiplus::FontFamily();
        int num = 0;
        if (collection->GetFamilies(1, ff, &num) != Gdiplus::Ok || num <= 0) {
            delete ff;
            throw ex_invalid_state("cannot load embedded font " + file);
        }
        _family = FamilyPtr(ff);
        KeepCollection(collection);

        // Search order: regular -> bold -> italic -> bold-italic.
        const int order[] = {Gdiplus::FontStyleRegular, Gdiplus::FontStyleBold,
                             Gdiplus::FontStyleItalic, Gdiplus::FontStyleBoldItalic};
        int s = -1;
        for (int candidate : order) {
            if (_family->IsStyleAvailable(candidate)) {
                s = candidate;
                break;
            }
        }
        if (s < 0) throw ex_invalid_state("no available font in file " + file);
        _style = s;
        _typeface = sptr<Gdiplus::Font>(
            new Gdiplus::Font(_family.get(), _size, _style, Gdiplus::UnitPixel));
    }

    float getSize() const override { return _size; }

    sptr<Font> deriveFont(int style) const override {
        auto* f = new Font_win32();
        f->_family = _family;
        f->_size = _size;
        int s = ConvertStyle(style);
        if (s < 0 || !_family->IsStyleAvailable(s)) s = _style;
        f->_style = s;
        f->_typeface = sptr<Gdiplus::Font>(
            new Gdiplus::Font(_family.get(), _size, s, Gdiplus::UnitPixel));
        return sptr<Font>(f);
    }

    bool operator==(const Font& ft) const override {
        const auto& f = static_cast<const Font_win32&>(ft);
        return _typeface.get() == f._typeface.get() && _size == f._size;
    }

    bool operator!=(const Font& f) const override { return !(*this == f); }

    static int ConvertStyle(int style) {
        switch (style) {
            case PLAIN: return Gdiplus::FontStyleRegular;
            case BOLD: return Gdiplus::FontStyleBold;
            case ITALIC: return Gdiplus::FontStyleItalic;
            case BOLDITALIC: return Gdiplus::FontStyleBoldItalic;
            default: return -1;
        }
    }
};

// ---------------------------------------------------------------------------
// TextLayout
// ---------------------------------------------------------------------------
class TextLayout_win32 : public TextLayout {
private:
    sptr<Font_win32> _font;
    std::wstring _txt;

    static Gdiplus::Graphics* ScratchGraphics() {
        static Gdiplus::Bitmap* image = nullptr;
        static Gdiplus::Graphics* graphics = nullptr;
        if (graphics == nullptr) {
            EnsureGdiplus();
            image = new Gdiplus::Bitmap(1, 1, PixelFormat32bppARGB);
            graphics = Gdiplus::Graphics::FromImage(image);
            graphics->SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        }
        return graphics;
    }

    static const Gdiplus::StringFormat* Typographic() {
        static const Gdiplus::StringFormat* format = Gdiplus::StringFormat::GenericTypographic();
        return format;
    }

public:
    TextLayout_win32(const std::wstring& src, const sptr<Font_win32>& font)
        : _font(font), _txt(src) {
        ScratchGraphics();
        Typographic();
    }

    void getBounds(Rect& bounds) override {
        Gdiplus::Graphics* g = ScratchGraphics();
        const int em = _font->_family->GetEmHeight(_font->_style);
        const int ascent = _font->_family->GetCellAscent(_font->_style);
        const float ap = em > 0 ? _font->getSize() * ascent / em : _font->getSize();
        Gdiplus::RectF measured;
        g->MeasureString(_txt.c_str(), static_cast<INT>(_txt.size()), _font->_typeface.get(),
                         Gdiplus::PointF(0.0f, 0.0f), Typographic(), &measured);
        bounds.x = 0.0f;
        bounds.y = -ap;
        bounds.w = measured.Width;
        bounds.h = measured.Height;
    }

    void draw(Graphics2D& g2, float x, float y) override {
        const Font* prev = g2.getFont();
        g2.setFont(_font.get());
        g2.drawText(_txt, x, y);
        g2.setFont(prev);
    }
};

// ---------------------------------------------------------------------------
// Graphics2D
// ---------------------------------------------------------------------------
class Graphics2D_win32 : public Graphics2D {
private:
    static const Font* DefaultFont() {
        static const Font* font = nullptr;
        if (font == nullptr) {
            EnsureGdiplus();
            font = new Font_win32("Arial", PLAIN, 72.0f);
        }
        return font;
    }

    color _color = black;
    const Font* _font = nullptr;
    Stroke _stroke;
    Gdiplus::Graphics* _g = nullptr;
    Gdiplus::Pen* _pen = nullptr;
    Gdiplus::SolidBrush* _brush = nullptr;
    float _sx = 1.0f;
    float _sy = 1.0f;

public:
    explicit Graphics2D_win32(Gdiplus::Graphics* g) : _g(g) {
        _font = DefaultFont();
        _pen = new Gdiplus::Pen(Gdiplus::Color(_color));
        _brush = new Gdiplus::SolidBrush(Gdiplus::Color(_color));
        _g->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        _g->SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        _g->SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    }

    ~Graphics2D_win32() {
        delete _pen;
        delete _brush;
    }

    void setColor(color c) override {
        _color = c;
        _pen->SetColor(Gdiplus::Color(c));
        _brush->SetColor(Gdiplus::Color(c));
    }

    color getColor() const override { return _color; }

    void setStroke(const Stroke& s) override {
        _stroke = s;
        _pen->SetWidth(s.lineWidth);
        Gdiplus::LineCap cap = Gdiplus::LineCapFlat;
        switch (s.cap) {
            case CAP_BUTT: cap = Gdiplus::LineCapFlat; break;
            case CAP_ROUND: cap = Gdiplus::LineCapRound; break;
            case CAP_SQUARE: cap = Gdiplus::LineCapSquare; break;
        }
        _pen->SetLineCap(cap, cap, Gdiplus::DashCapFlat);
        Gdiplus::LineJoin join = Gdiplus::LineJoinRound;
        switch (s.join) {
            case JOIN_BEVEL: join = Gdiplus::LineJoinBevel; break;
            case JOIN_MITER: join = Gdiplus::LineJoinMiter; break;
            case JOIN_ROUND: join = Gdiplus::LineJoinRound; break;
        }
        _pen->SetLineJoin(join);
        if (s.miterLimit > 0.0f) _pen->SetMiterLimit(s.miterLimit);
    }

    const Stroke& getStroke() const override { return _stroke; }

    void setStrokeWidth(float w) override {
        _stroke.lineWidth = w;
        _pen->SetWidth(w);
    }

    const Font* getFont() const override { return _font; }

    void setFont(const Font* font) override {
        if (font != nullptr) _font = font;
    }

    void translate(float dx, float dy) override { _g->TranslateTransform(dx, dy); }

    void scale(float sx, float sy) override {
        _sx *= sx;
        _sy *= sy;
        _g->ScaleTransform(sx, sy);
    }

    void rotate(float angle) override { _g->RotateTransform(angle / static_cast<float>(PI) * 180.0f); }

    void rotate(float angle, float px, float py) override {
        _g->TranslateTransform(px, py);
        _g->RotateTransform(angle / static_cast<float>(PI) * 180.0f);
        _g->TranslateTransform(-px, -py);
    }

    void reset() override {
        _g->ResetTransform();
        _sx = _sy = 1.0f;
    }

    float sx() const override { return _sx; }

    float sy() const override { return _sy; }

    void drawChar(wchar_t c, float x, float y) override {
        const wchar_t str[2] = {c, L'\0'};
        drawText(str, x, y);
    }

    void drawText(const std::wstring& c, float x, float y) override {
        const auto* f = static_cast<const Font_win32*>(_font);
        if (f == nullptr || _g == nullptr || c.empty()) return;
        const int em = f->_family->GetEmHeight(f->_style);
        const int ascent = f->_family->GetCellAscent(f->_style);
        const float ap = em > 0 ? f->getSize() * ascent / em : f->getSize();
        const INT len = static_cast<INT>(c.size());
        Gdiplus::RectF padded, tight;
        // GDI+ pads DrawString's layout box with its default format; measure
        // both formats so the left bearing can be removed before drawing.
        _g->MeasureString(c.c_str(), len, f->_typeface.get(), Gdiplus::PointF(0.0f, 0.0f), &padded);
        _g->MeasureString(c.c_str(), len, f->_typeface.get(), Gdiplus::PointF(0.0f, 0.0f),
                          Gdiplus::StringFormat::GenericTypographic(), &tight);
        const float off = (padded.Width - tight.Width) * 0.5f;
        _g->DrawString(c.c_str(), len, f->_typeface.get(), Gdiplus::PointF(x - off, y - ap), _brush);
    }

    void drawLine(float x1, float y1, float x2, float y2) override {
        _g->DrawLine(_pen, x1, y1, x2, y2);
    }

    void drawRect(float x, float y, float w, float h) override {
        _g->DrawRectangle(_pen, x, y, w, h);
    }

    void fillRect(float x, float y, float w, float h) override {
        _g->FillRectangle(_brush, x, y, w, h);
    }

    void drawRoundRect(float x, float y, float w, float h, float rx, float ry) override {
        // MicroTeX only rounds boxes for \boxed-like decorations; a plain rect
        // keeps the geometry right when no path helper is at hand.
        (void) rx;
        (void) ry;
        drawRect(x, y, w, h);
    }

    void fillRoundRect(float x, float y, float w, float h, float rx, float ry) override {
        (void) rx;
        (void) ry;
        fillRect(x, y, w, h);
    }
};

Font* Font::create(const std::string& file, float s) { return new Font_win32(file, s); }

sptr<Font> Font::_create(const std::string& name, int style, float size) {
    return sptr<Font>(new Font_win32(name, style, size));
}

sptr<TextLayout> TextLayout::create(const std::wstring& src, const sptr<Font>& font) {
    auto f = std::dynamic_pointer_cast<Font_win32>(font);
    return sptr<TextLayout>(new TextLayout_win32(src, f));
}

} // namespace tex

namespace jrim {

bool MathEngineReady() {
    static std::once_flag once;
    static bool ready = false;
    std::call_once(once, [] {
        EnsureGdiplus();
        // TeX fonts are embedded as MTXFONT resources; LaTeX::init only builds
        // its compile-in symbol/metric tables and needs no res/ directory on disk.
        try {
            tex::LaTeX::init("");
            ready = true;
        } catch (...) {
            ready = false;
        }
    });
    return ready;
}

bool RenderMathBitmap(const std::wstring& latex, float pixelSize, uint32_t argb, MathBitmap& out) {
    if (!MathEngineReady() || latex.empty()) return false;
    const float size = std::max(1.0f, pixelSize);
    try {
        // width = 0 keeps the render box tight around the formula (no wrapping,
        // no fixed width) so PaintMath can centre or scale it itself.
        tex::TeXRender* render = tex::LaTeX::parse(latex, 0, size, size * 0.6f, argb);
        if (render == nullptr) return false;
        const int w = render->getWidth();
        const int h = render->getHeight();
        if (w <= 0 || h <= 0) {
            delete render;
            return false;
        }
        // One pixel of transparent margin on every side: antialiased glyph
        // edges and rule lines can otherwise land half outside the bitmap.
        const int pad = 1;
        const int bw = w + pad * 2;
        const int bh = h + pad * 2;
        Gdiplus::Bitmap bmp(bw, bh, PixelFormat32bppARGB);
        if (bmp.GetLastStatus() != Gdiplus::Ok) {
            delete render;
            return false;
        }
        {
            Gdiplus::Graphics g(&bmp);
            g.Clear(Gdiplus::Color(0, 0, 0, 0));
            tex::Graphics2D_win32 g2(&g);
            render->draw(g2, pad, pad);
        }
        Gdiplus::Rect lockRect(0, 0, bw, bh);
        Gdiplus::BitmapData data{};
        if (bmp.LockBits(&lockRect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) !=
            Gdiplus::Ok) {
            delete render;
            return false;
        }
        out.bitmap.width = bw;
        out.bitmap.height = bh;
        out.bitmap.pixels.resize(static_cast<size_t>(bw) * static_cast<size_t>(bh));
        const auto* base = static_cast<const uint8_t*>(data.Scan0);
        for (int y = 0; y < bh; ++y) {
            const auto* row = reinterpret_cast<const uint32_t*>(base + static_cast<ptrdiff_t>(y) * data.Stride);
            std::memcpy(out.bitmap.pixels.data() + static_cast<size_t>(y) * bw, row,
                        static_cast<size_t>(bw) * sizeof(uint32_t));
        }
        bmp.UnlockBits(&data);
        const float baselinePx = static_cast<float>(pad) + render->getBaseline() * static_cast<float>(h);
        out.width = static_cast<float>(bw);
        out.height = static_cast<float>(bh);
        out.baseline = baselinePx;
        delete render;
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace jrim
