// SPDX-License-Identifier: MIT
#include "JmarkHost.h"
#include "SlashMenu.h"
#include "ThemePicker.h"
#include "Widgets.h"

#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <unordered_map>

#include <imm.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <windowsx.h>

#include "D2DRender.h"
#include "Image.h"
#include "SoftwareRender.h"
#include "Mvvm.h"
#include "TextInput.h"
#include "UpdateCheck.h"
#include "Widgets.h"

#include <atomic>
#include <thread>

namespace jrim {

using Microsoft::WRL::ComPtr;

JmarkHost* JmarkHost::instance_ = nullptr;

struct JmarkHost::AboutProbe {
    std::atomic<bool> done{false};
    update::UpdateResult result;
};

// DirectWrite-backed text measurement with family-aware caching. Werfs'
// DWriteTextService omits the family from its layout-cache key, so measuring
// the same word in the prose font and in Consolas (inline code) returned one
// font's advance for both and broke wrapping against the painter.
class JmarkTextService final : public wui::ITextService {
public:
    explicit JmarkTextService(IDWriteFactory* dwrite) : dwrite_(dwrite) {}
    bool Valid() const { return dwrite_ != nullptr; }

    wui::Size Measure(const std::wstring& text, float fontSize, int weight,
                      const std::wstring& family, bool italic = false) override {
        if (!dwrite_) return wui::FakeTextService{}.Measure(text, fontSize, weight, family, italic);
        if (text.empty()) return wui::Size{0, fontSize * 1.33f};
        const std::wstring key = text + L"|" + std::to_wstring(fontSize) + L"|" +
                                 std::to_wstring(weight) + L"|" + family +
                                 (italic ? L"|i" : L"|n");
        auto it = layouts_.find(key);
        if (it == layouts_.end()) {
            if (layouts_.size() > 2048) layouts_.clear();
            ComPtr<IDWriteTextFormat> format;
            HRESULT hr = dwrite_->CreateTextFormat(
                family.empty() ? L"Segoe UI" : family.c_str(), nullptr,
                static_cast<DWRITE_FONT_WEIGHT>(wui::FontWeightToDWrite(weight)),
                italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, fontSize, L"", format.GetAddressOf());
            if (FAILED(hr)) return wui::FakeTextService{}.Measure(text, fontSize, weight, family, italic);
            ComPtr<IDWriteTextLayout> layout;
            hr = dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                           format.Get(), 10000.0f, 1000.0f,
                                           layout.GetAddressOf());
            if (FAILED(hr)) return wui::FakeTextService{}.Measure(text, fontSize, weight, family, italic);
            it = layouts_.emplace(key, std::move(layout)).first;
        }
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(it->second->GetMetrics(&metrics))) {
            return wui::FakeTextService{}.Measure(text, fontSize, weight, family, italic);
        }
        return wui::Size{metrics.width, metrics.height};
    }

    float LineHeight(float fontSize, const std::wstring&) override {
        return fontSize * 1.33f;
    }

private:
    IDWriteFactory* dwrite_ = nullptr;
    std::unordered_map<std::wstring, ComPtr<IDWriteTextLayout>> layouts_;
};

struct JmarkHost::AppState {
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1HwndRenderTarget> target;
    std::unordered_map<uint32_t, ComPtr<ID2D1SolidColorBrush>> brushes;
    std::unordered_map<std::wstring, ComPtr<IDWriteTextFormat>> formats;
    ShortcutTable shortcuts;
    std::unique_ptr<class JmarkTextService> textService;
};

JmarkHost::JmarkHost() { timeBeginPeriod(1); } // steady ~60 Hz frame pump for smooth animations
JmarkHost::~JmarkHost() { timeEndPeriod(1); }

namespace {

// Decodes a packed clipboard DIB into a top-down 32bpp image and writes it as
// PNG through WIC. 24bpp, 32bpp and bottom-up layouts all normalise through a
// DIB section, and an empty alpha channel (common in screenshots) is forced
// opaque so the pasted image is not invisible.
bool EncodeDibToPng(const BITMAPINFO* info, const std::wstring& path) {
    if (!info) return false;
    const BITMAPINFOHEADER& hdr = info->bmiHeader;
    const int width = static_cast<int>(hdr.biWidth);
    const int height = std::abs(static_cast<int>(hdr.biHeight));
    if (width <= 0 || height <= 0) return false;
    size_t palette = 0;
    if (hdr.biBitCount <= 8) {
        palette = sizeof(RGBQUAD) * (size_t{1} << hdr.biBitCount);
    } else if (hdr.biCompression == BI_BITFIELDS && hdr.biSize == sizeof(BITMAPINFOHEADER)) {
        palette = 3 * sizeof(DWORD);
    }
    const auto* bits = reinterpret_cast<const uint8_t*>(info) + hdr.biSize + palette;

    BITMAPINFO dst{};
    dst.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    dst.bmiHeader.biWidth = width;
    dst.bmiHeader.biHeight = -height; // top-down
    dst.bmiHeader.biPlanes = 1;
    dst.bmiHeader.biBitCount = 32;
    dst.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &dst, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap || !pixels) {
        if (bitmap) DeleteObject(bitmap);
        return false;
    }
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = dc ? SelectObject(dc, bitmap) : nullptr;
    const bool drawn = dc && StretchDIBits(dc, 0, 0, width, height, 0, 0, width, height,
                                           bits, info, DIB_RGB_COLORS, SRCCOPY) != 0;
    if (dc) {
        if (old) SelectObject(dc, old);
        DeleteDC(dc);
    }
    if (!drawn) {
        DeleteObject(bitmap);
        return false;
    }
    auto* rgba = static_cast<uint8_t*>(pixels);
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    for (size_t i = 0; i < count; ++i) rgba[i * 4 + 3] = 0xFF;

    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapFrameEncode> frame;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(factory.GetAddressOf()))) &&
        SUCCEEDED(factory->CreateStream(stream.GetAddressOf())) &&
        SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr,
                                         encoder.GetAddressOf())) &&
        SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(frame.GetAddressOf(), nullptr)) &&
        SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height)));
    if (ok) {
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        ok = SUCCEEDED(frame->SetPixelFormat(&format)) &&
             SUCCEEDED(frame->WritePixels(static_cast<UINT>(height),
                                          static_cast<UINT>(width * 4),
                                          static_cast<UINT>(width * 4 * height), rgba)) &&
             SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    }
    DeleteObject(bitmap);
    return ok;
}

} // namespace

bool ClipboardHasImage() {
    return IsClipboardFormatAvailable(CF_DIB) != FALSE;
}

bool SaveClipboardImageAsPng(const std::wstring& path) {
    if (!IsClipboardFormatAvailable(CF_DIB)) return false;
    if (!OpenClipboard(nullptr)) return false;
    bool ok = false;
    if (HANDLE handle = GetClipboardData(CF_DIB)) {
        if (auto* info = static_cast<BITMAPINFO*>(GlobalLock(handle))) {
            ok = EncodeDibToPng(info, path);
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return ok;
}

namespace {

constexpr int kDefaultWindowWidthDip = 1000;
constexpr int kDefaultWindowHeightDip = 820;

// ---------------------------------------------------------------------------
// PaintCtx implementation over a D2D HWND render target. Mirrors Werfs'
// SampleHost HwndPaintContext; kept here so the host can own its own window.
// ---------------------------------------------------------------------------
class D2DPaintContext final : public wui::PaintCtx {
public:
    D2DPaintContext(JmarkHost::AppState& app, const wui::ThemePalette& palette)
        : app_(app), palette_(palette) {}

    void FillRect(const wui::Rect& r, const wui::Color& c) override {
        if (auto* b = Brush(Tint(wui::ResolveColor(c, palette_)))) app_.target->FillRectangle(R(r), b);
    }
    void FillRoundRect(const wui::Rect& r, float radius, const wui::Color& c) override {
        if (auto* b = Brush(Tint(wui::ResolveColor(c, palette_)))) {
            app_.target->FillRoundedRectangle(D2D1::RoundedRect(R(r), radius, radius), b);
        }
    }
    void StrokeRect(const wui::Rect& r, const wui::Color& c, float width, float radius) override {
        if (auto* b = Brush(Tint(wui::ResolveColor(c, palette_)))) {
            app_.target->DrawRoundedRectangle(D2D1::RoundedRect(R(r), radius, radius), b, width);
        }
    }
    void FillEllipse(const wui::Rect& r, const wui::Color& c) override {
        if (auto* b = Brush(Tint(wui::ResolveColor(c, palette_)))) {
            app_.target->FillEllipse(D2D1::Ellipse(
                D2D1::Point2F(r.x + r.w * 0.5f, r.y + r.h * 0.5f), r.w * 0.5f, r.h * 0.5f), b);
        }
    }
    void FillPolygon(const wui::Point* pts, size_t count, const wui::Color& c) override {
        auto* b = Brush(Tint(wui::ResolveColor(c, palette_)));
        if (!b || !pts || count < 3) return;
        ComPtr<ID2D1Factory> factory;
        app_.target->GetFactory(factory.GetAddressOf());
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
        app_.target->FillGeometry(geometry.Get(), b);
    }
    void DrawLine(const wui::Point& a, const wui::Point& b, const wui::Color& c,
                  float width) override {
        if (auto* brush = Brush(Tint(wui::ResolveColor(c, palette_)))) {
            app_.target->DrawLine(D2D1::Point2F(a.x, a.y), D2D1::Point2F(b.x, b.y), brush, width);
        }
    }
    void DrawBitmap(const wui::Bitmap* bitmap, const wui::Rect& dest,
                    const wui::Rect* /*clip*/) override {
        if (!bitmap || !bitmap->Valid()) return;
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
        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(app_.target->CreateBitmap(
                D2D1::SizeU(static_cast<UINT32>(bitmap->width), static_cast<UINT32>(bitmap->height)),
                premul.data(), static_cast<UINT32>(bitmap->width) * 4, props, d2d.GetAddressOf()))) {
            return;
        }
        app_.target->DrawBitmap(d2d.Get(), R(dest), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    void DrawText(const std::wstring& text, const wui::Rect& r, const wui::Color& c,
                  float fontSize, int weight, wui::TextAlign align,
                  const std::wstring& family, bool italic = false) override {
        DrawTextImpl(text, r, c, fontSize, weight, align, family, italic, false);
    }
    void DrawTextSingleLine(const std::wstring& text, const wui::Rect& r, const wui::Color& c,
                            float fontSize, int weight, wui::TextAlign align,
                            const std::wstring& family, bool italic = false) override {
        DrawTextImpl(text, r, c, fontSize, weight, align, family, italic, true);
    }
    void PushClip(const wui::Rect& r) override {
        app_.target->PushAxisAlignedClip(R(r), D2D1_ANTIALIAS_MODE_ALIASED);
    }
    void PopClip() override { app_.target->PopAxisAlignedClip(); }
    void PushOpacity(float multiplier) override { opacities_.push_back(multiplier); }
    void PopOpacity() override { if (!opacities_.empty()) opacities_.pop_back(); }
    // Render-only motion: a widget rotates/scales around its own pivot without
    // touching layout. Coordinates stay in DIPs, the target's DPI matrix still
    // applies underneath.
    void PushTransform(const wui::PaintTransform& t) override {
        D2D1_MATRIX_3X2_F current{};
        app_.target->GetTransform(&current);
        transforms_.push_back(current);
        const D2D1_POINT_2F pivot = D2D1::Point2F(t.pivot.x, t.pivot.y);
        const D2D1_MATRIX_3X2_F local =
            D2D1::Matrix3x2F::Scale(t.scaleX, t.scaleY, pivot) *
            D2D1::Matrix3x2F::Rotation(t.rotation, pivot) *
            D2D1::Matrix3x2F::Translation(t.translate.x, t.translate.y);
        app_.target->SetTransform(current * local);
    }
    void PopTransform() override {
        if (transforms_.empty()) return;
        app_.target->SetTransform(transforms_.back());
        transforms_.pop_back();
    }

private:
    static D2D1_RECT_F R(const wui::Rect& r) {
        return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h);
    }
    wui::Color Tint(wui::Color c) const {
        if (c.token != wui::Token::None) return c;
        for (float o : opacities_) c.a *= o;
        return c;
    }
    ID2D1SolidColorBrush* Brush(const wui::Color& c) {
        const uint32_t key = (static_cast<uint32_t>(c.a * 255 + 0.5f) << 24) |
                             (static_cast<uint32_t>(c.r * 255 + 0.5f) << 16) |
                             (static_cast<uint32_t>(c.g * 255 + 0.5f) << 8) |
                              static_cast<uint32_t>(c.b * 255 + 0.5f);
        auto it = app_.brushes.find(key);
        if (it != app_.brushes.end()) return it->second.Get();
        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(app_.target->CreateSolidColorBrush(
                D2D1::ColorF(c.r, c.g, c.b, c.a), brush.GetAddressOf()))) return nullptr;
        return app_.brushes.emplace(key, brush).first->second.Get();
    }
    void DrawTextImpl(const std::wstring& text, const wui::Rect& r, const wui::Color& c,
                      float fontSize, int weight, wui::TextAlign align,
                      const std::wstring& family, bool italic, bool noWrap) {
        auto* b = Brush(Tint(wui::ResolveColor(c, palette_)));
        auto* f = Format(fontSize, weight, family, italic, noWrap);
        if (!b || !f || text.empty()) return;
        f->SetTextAlignment(align == wui::TextAlign::Center ? DWRITE_TEXT_ALIGNMENT_CENTER
                            : align == wui::TextAlign::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                             : DWRITE_TEXT_ALIGNMENT_LEADING);
        app_.target->DrawText(text.c_str(), static_cast<UINT32>(text.size()), f, R(r), b,
                              D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    IDWriteTextFormat* Format(float fontSize, int weight, const std::wstring& family,
                              bool italic, bool noWrap) {
        const std::wstring key = std::to_wstring(static_cast<int>(fontSize * 4)) + L"/" +
                                 std::to_wstring(weight) + L"/" + family +
                                 (italic ? L"/i" : L"/n") + (noWrap ? L"/1" : L"/0");
        auto it = app_.formats.find(key);
        if (it != app_.formats.end()) return it->second.Get();
        ComPtr<IDWriteTextFormat> format;
        if (FAILED(app_.dwrite->CreateTextFormat(
                family.empty() ? L"Segoe UI" : family.c_str(), nullptr,
                static_cast<DWRITE_FONT_WEIGHT>(wui::FontWeightToDWrite(weight)),
                italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, fontSize, L"",
                format.GetAddressOf()))) return nullptr;
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (noWrap) format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return app_.formats.emplace(key, format).first->second.Get();
    }

    JmarkHost::AppState& app_;
    const wui::ThemePalette& palette_;
    std::vector<float> opacities_;
    std::vector<D2D1_MATRIX_3X2_F> transforms_;
};

std::wstring ReadImeString(HWND hwnd, DWORD which) {
    HIMC imc = ImmGetContext(hwnd);
    if (!imc) return {};
    const LONG bytes = ImmGetCompositionStringW(imc, which, nullptr, 0);
    std::wstring result;
    if (bytes > 0) {
        result.resize(static_cast<size_t>(bytes) / sizeof(wchar_t));
        ImmGetCompositionStringW(imc, which, result.data(), bytes);
    }
    ImmReleaseContext(hwnd, imc);
    return result;
}

int Modifiers() {
    int mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= wui::ModCtrl;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= wui::ModShift;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= wui::ModAlt;
    return mods;
}

std::weak_ptr<wui::Widget> Track(wui::Widget* w) {
    if (!w) return {};
    try { return w->shared_from_this(); } catch (const std::bad_weak_ptr&) { return {}; }
}

// A keydown only gets a WM_CHAR partner for a plain (or Shift) character key.
// Ctrl+K V ends with a plain V: the shortcut consumes the keydown, but Windows
// still translates that same press into WM_CHAR, which would type 'v' into the
// editor. Ctrl chords and function keys produce no WM_CHAR at all.
bool HasCharPartner(int vk, int modifiers) {
    if (modifiers & (wui::ModCtrl | wui::ModAlt)) return false;
    const UINT mapped = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_CHAR);
    return mapped != 0 && !(mapped & 0x80000000); // high bit marks a dead key
}

// The .rc resource is the file icon; taskbar / Alt-Tab need WM_SETICON with the
// sizes the system actually uses (port of the first edition's ApplyWindowIcon).
void ApplyWindowIcon(HWND hwnd, HINSTANCE instance) {
    if (!hwnd || !instance) return;
    auto load = [instance](int size) -> HICON {
        return static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                             size, size, LR_DEFAULTCOLOR | LR_SHARED));
    };
    if (HICON icon = load(GetSystemMetrics(SM_CXICON))) {
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
    }
    if (HICON icon = load(GetSystemMetrics(SM_CXSMICON))) {
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
    }
}

} // namespace

// ===========================================================================
int JmarkHost::Run(HINSTANCE instance, wui::WidgetPtr root, const Options& options) {
    instance_ = this;
    root_ = std::move(root);
    options_ = options;
    app_ = std::make_unique<AppState>();

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto images = std::unique_ptr<wui::IImageService>(wui::CreateWicImageService());
    wui::SetImageService(images.get());

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, app_->d2d.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(app_->dwrite.GetAddressOf()));
    app_->textService = std::make_unique<JmarkTextService>(app_->dwrite.Get());
    if (app_->textService->Valid()) wui::TextSystem::Set(app_->textService.get());
    wui::ClipboardSystem::Set(wui::CreateWin32ClipboardService());

    for (const auto& pair : options_.accelerators) {
        const std::string spec = wui::WideToUtf8(pair.first);
        const bool priority =
            std::find(options_.priorityAccelerators.begin(),
                      options_.priorityAccelerators.end(), pair.first) !=
            options_.priorityAccelerators.end();
        // Capture the command by value: the lambda outlives this loop, and the
        // command objects themselves are owned by the binding list in main.cpp.
        const wui::RefPtr command = pair.second;
        app_->shortcuts.Add(spec, [command]() {
            if (auto* cmd = dynamic_cast<wui::ICommand*>(command.get())) {
                if (cmd->CanExecute()) cmd->Execute();
            }
        }, priority);
    }

    const wchar_t* className = L"JmarkWindow";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &JmarkHost::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(instance, MAKEINTRESOURCE(1));
    wc.lpszClassName = className;
    RegisterClassExW(&wc);

    constexpr DWORD windowStyle = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX |
                                  WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN;
    const float createScale = std::max(1.0f, GetDpiForSystem() / 96.0f);
    RECT wanted{0, 0,
        static_cast<long>(std::lround(kDefaultWindowWidthDip * createScale)),
        static_cast<long>(std::lround(kDefaultWindowHeightDip * createScale))};
    AdjustWindowRectEx(&wanted, windowStyle, FALSE, 0);
    const int defW = wanted.right - wanted.left;
    const int defH = wanted.bottom - wanted.top;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = work.left + std::max(0L, (work.right - work.left - defW) / 2);
    int y = work.top + std::max(0L, (work.bottom - work.top - defH) / 3);
    int w = defW;
    int h = defH;
    bool restoreSize = false;
    if (hasPlacement_ && initW_ > 0 && initH_ > 0) {
        // A monitor may have gone away since the last run: only reuse the saved
        // frame when enough of it still lands on a visible desktop.
        const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        const bool visible = initX_ < vx + vw - 80 && initX_ + initW_ > vx + 80 &&
                             initY_ < vy + vh - 40 && initY_ + 80 > vy;
        if (visible) {
            x = initX_;
            y = initY_;
            w = initW_;
            h = initH_;
            restoreSize = true;
        }
    }
    hwnd_ = CreateWindowExW(0, className, options_.title.c_str(), windowStyle,
                            x, y, w, h,
                            nullptr, nullptr, instance, this);
    if (!hwnd_) {
        std::fwprintf(stderr, L"CreateWindowExW failed: %lu\n", GetLastError());
        return 1;
    }
    ApplyWindowCorners();
    ApplyWindowIcon(hwnd_, instance);
    DragAcceptFiles(hwnd_, TRUE);
    scale_ = static_cast<float>(GetDpiForWindow(hwnd_)) / 96.0f;
    if (!restoreSize) {
        wanted = RECT{0, 0,
            static_cast<long>(std::lround(kDefaultWindowWidthDip * scale_)),
            static_cast<long>(std::lround(kDefaultWindowHeightDip * scale_))};
        AdjustWindowRectEx(&wanted, windowStyle, FALSE, 0);
        SetWindowPos(hwnd_, nullptr, x, y,
                     wanted.right - wanted.left, wanted.bottom - wanted.top,
                     SWP_NOZORDER);
    }
    ShowWindow(hwnd_, initMax_ ? SW_SHOWMAXIMIZED : SW_SHOW);
    UpdateWindow(hwnd_);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    wui::TextSystem::Set(nullptr);
    wui::ClipboardSystem::Set(nullptr);
    wui::TextInputSystem::Set(nullptr);
    return static_cast<int>(msg.wParam);
}

void JmarkHost::EnsureTarget() {
    if (app_->target) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    app_->d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
        D2D1::HwndRenderTargetProperties(hwnd_,
            D2D1::SizeU(static_cast<UINT32>(rc.right - rc.left),
                        static_cast<UINT32>(rc.bottom - rc.top))),
        app_->target.GetAddressOf());
    if (app_->target) {
        // A per-monitor-aware process keeps GetDpiForSystem() at the primary
        // monitor's DPI: a DPI-0 target would draw 1 DIP per physical pixel on a
        // 200% secondary monitor, squeezing the UI into the top-left quarter.
        const UINT dpi = GetDpiForWindow(hwnd_);
        const float targetDpi = dpi > 0 ? static_cast<float>(dpi) : scale_ * 96.0f;
        if (dpi > 0) scale_ = targetDpi / 96.0f;
        app_->target->SetDpi(targetDpi, targetDpi);
        app_->target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        app_->brushes.clear();
        app_->formats.clear();
    }
}

void JmarkHost::Paint() {
    EnsureTarget();
    if (!app_->target || !root_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    // A failing layout or paint must never unwind through WndProc: an uncaught
    // C++ exception across DispatchMessageW terminates the process and leaves
    // the window half-painted (blank) because EndDraw never runs.
    try {
        root_->ForceLayout(wui::Size{static_cast<float>(rc.right - rc.left) / scale_,
                                     static_cast<float>(rc.bottom - rc.top) / scale_});
    } catch (...) {
        return;
    }
    const Theme theme = options_.theme ? options_.theme() : kDefaultTheme;
    const wui::ThemePalette palette = MakeThemePalette(theme);
    const wui::Color bg = palette.colors[static_cast<int>(wui::Token::AppBackground)];
    bool inDraw = false;
    try {
        app_->target->BeginDraw();
        inDraw = true;
        app_->target->Clear(D2D1::ColorF(bg.r, bg.g, bg.b, 1.0f));
        D2DPaintContext ctx(*app_, palette);
        root_->PaintTree(ctx, palette);

        // A normal popup keeps a rounded stroke; maximized fills the screen square.
        const float frameRadius = IsZoomed(hwnd_) ? 0.0f : 9.0f;
        const float frameW = static_cast<float>(rc.right - rc.left) / scale_;
        const float frameH = static_cast<float>(rc.bottom - rc.top) / scale_;
        ctx.StrokeRect(wui::Rect{0.5f, 0.5f, frameW - 1.0f, frameH - 1.0f},
                       palette.colors[static_cast<int>(wui::Token::TextDisabled)], 1.0f,
                       frameRadius);
        // Painted last, outside the root's overlay slot: a tooltip is informational
        // only and must not take pointer or keyboard focus from the document.
        if (tooltip_ && tooltip_->Active()) tooltip_->Paint(ctx, palette);
        const HRESULT hr = app_->target->EndDraw();
        inDraw = false;
        if (FAILED(hr)) {
            // Device loss can surface as errors other than D2DERR_RECREATE_TARGET.
            // Drop the target so the next paint recreates it instead of staying blank.
            app_->target.Reset();
            app_->brushes.clear();
            if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
        }
    } catch (...) {
        if (inDraw && app_->target) app_->target->EndDraw();
        OutputDebugStringW(L"JmarkHost::Paint swallowed an exception\n");
    }
}

void JmarkHost::OnFrame(float dt) {
    if (options_.onFrame) {
        if (options_.onFrame(dt)) root_->Invalidate(wui::AffectsRender);
    }
    // Release an inactive or detached slash menu here (off its call stack).
    if (slash_ && (!slash_->Active() || !root_ || root_->Overlay() != slash_.get())) {
        if (root_ && root_->Overlay() == slash_.get()) root_->SetOverlay(nullptr);
        slash_.reset();
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }
    // Theme swatch studio: advance particles/glow animations and keep repainting
    // at the frame pump rate while it is visible; release off its call stack.
    if (themePicker_) {
        if (!themePicker_->Active() || !root_ || root_->Overlay() != themePicker_.get()) {
            if (root_ && root_->Overlay() == themePicker_.get()) root_->SetOverlay(nullptr);
            themePicker_.reset();
            if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
        } else {
            themePicker_->SetBounds(root_->Bounds());
            // Idle picker (entrance settled, pointer at rest, no pending theme
            // change): skip ticking and repainting so an open picker costs no CPU.
            if (themePicker_->NeedsAnimation()) {
                themePicker_->Tick(dt);
                if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
            }
        }
    }
    // Apply the background update-check result once the worker finishes.
    if (aboutProbe_ && aboutProbe_->done.load(std::memory_order_acquire)) {
        const update::UpdateResult result = aboutProbe_->result;
        aboutProbe_.reset();
        if (about_) {
            if (!result.ok) {
                about_->SetUpdateState(AboutLayer::UpdateState::Failed);
            } else if (result.newer) {
                about_->SetUpdateState(AboutLayer::UpdateState::Available, result.version,
                                       result.downloadUrl);
            } else {
                about_->SetUpdateState(AboutLayer::UpdateState::UpToDate);
            }
            if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
    // Show the hover label only after the pointer has settled on the tab, the
    // same short delay a native tooltip uses.
    if (tipPending_ && std::chrono::steady_clock::now() >= tipDeadline_) {
        tipPending_ = false;
        if (root_) {
            const auto b = root_->Bounds();
            tooltip_ = wui::MakeToolTipLayer(pendingTipText_, pendingTipAnchor_,
                                             wui::Size{b.w, b.h});
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
    if (root_->LayoutDirty() || root_->PaintDirty()) InvalidateRect(hwnd_, nullptr, FALSE);
}

wui::OverlayLayer* JmarkHost::CurrentOverlay() {
    if (!root_) return nullptr;
    auto* layer = root_->Overlay();
    if (layer && !layer->Active()) {
        root_->SetOverlay(nullptr);
        menu_.reset();
        confirm_.reset();
        about_.reset();
        help_.reset();
        slash_.reset();
        themePicker_.reset();
        return nullptr;
    }
    return layer;
}

void JmarkHost::PrepareOverlay() {
    if (!root_) return;
    if (auto* layer = CurrentOverlay()) {
        const wui::Size available{root_->Bounds().w, root_->Bounds().h};
        if (confirm_.get() == layer) {
            wui::PrepareDialogLayerSizing(layer, available);
        } else if (about_.get() == layer) {
            about_->SetBounds(root_->Bounds());
        } else if (help_.get() == layer) {
            help_->SetBounds(root_->Bounds());
        } else if (slash_.get() == layer) {
            slash_->SetBounds(root_->Bounds());
        } else if (themePicker_.get() == layer) {
            themePicker_->SetBounds(root_->Bounds());
        } else {
            wui::PrepareMenuLayerSizing(layer, available);
        }
    }
}

void JmarkHost::ResetSlashMenu() {
    if (root_ && slash_ && root_->Overlay() == slash_.get()) root_->SetOverlay(nullptr);
    slash_.reset();
}

void JmarkHost::ShowMenu(std::vector<wui::PopupMenuItem> items, wui::Point anchor) {
    HideToolTip();
    PrepareOverlay();
    ResetSlashMenu();
    menu_ = wui::MakeMenuLayer(std::move(items), anchor, [this]() {
        if (root_) root_->SetOverlay(nullptr);
        menu_.reset();
        InvalidateRect(hwnd_, nullptr, FALSE);
    });
    wui::SetMenuHoverOnOpen(menu_.get(), true);
    if (root_) {
        // The layer is created with a default 1920x1080 surface; give it the real
        // window size before it is shown so bottom-anchored menus flip upward on
        // the very first paint instead of being clipped.
        wui::PrepareMenuLayerSizing(menu_.get(),
                                    wui::Size{root_->Bounds().w, root_->Bounds().h});
        root_->SetOverlay(menu_.get());
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void JmarkHost::CloseMenu() {
    if (menu_) { menu_.reset(); if (root_) root_->SetOverlay(nullptr); }
}

void JmarkHost::ShowThemePicker(wui::Point anchor) {
    if (!root_) return;
    HideToolTip();
    if (themePicker_ && root_->Overlay() == themePicker_.get()) root_->SetOverlay(nullptr);
    themePicker_.reset();
    menu_.reset();
    confirm_.reset();
    about_.reset();
    help_.reset();
    ResetSlashMenu();
    const Theme current = options_.theme ? options_.theme() : kDefaultTheme;
    themePicker_ = std::make_unique<ThemePickerLayer>(current, anchor);
    themePicker_->SetBounds(root_->Bounds());
    themePicker_->OnPreviewTheme = [this](Theme t) {
        if (options_.onThemePreview) options_.onThemePreview(t);
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    };
    themePicker_->OnCommitTheme = [this](Theme t) {
        if (options_.onThemeCommit) options_.onThemeCommit(t);
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    };
    root_->SetOverlay(themePicker_.get());
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void JmarkHost::CloseThemePicker() {
    if (!themePicker_) return;
    themePicker_->Cancel();
    if (root_ && root_->Overlay() == themePicker_.get()) root_->SetOverlay(nullptr);
    themePicker_.reset();
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

bool JmarkHost::IsThemePickerOpen() const {
    return themePicker_ && themePicker_->Active() && root_ &&
           root_->Overlay() == themePicker_.get();
}

Theme JmarkHost::PersistentTheme(Theme fallback) const {
    return themePicker_ ? themePicker_->CommittedTheme() : fallback;
}

void JmarkHost::ShowSlashMenu(const std::wstring& query,
                              const wui::CompositionCaret& caret,
                              std::function<void(SlashKind)> onSelect) {
    if (!root_) return;
    HideToolTip();
    menu_.reset();
    confirm_.reset();
    about_.reset();
    help_.reset();
    ResetSlashMenu();
    slash_ = std::make_unique<SlashMenuLayer>();
    slash_->SetBounds(root_->Bounds());
    slash_->SetAnchor(caret);
    slash_->SetQuery(query);
    slash_->OnSelect = std::move(onSelect);
    root_->SetOverlay(slash_.get());
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void JmarkHost::UpdateSlashMenu(const std::wstring& query,
                                const wui::CompositionCaret& caret) {
    if (!slash_ || !slash_->Active() || !root_) return;
    slash_->SetBounds(root_->Bounds());
    slash_->SetAnchor(caret);
    slash_->SetQuery(query);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void JmarkHost::CloseSlashMenu() {
    if (!slash_) return;
    if (root_ && root_->Overlay() == slash_.get()) root_->SetOverlay(nullptr);
    slash_.reset();
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

bool JmarkHost::IsSlashMenuOpen() const {
    return slash_ && slash_->Active() && root_ && root_->Overlay() == slash_.get();
}

bool JmarkHost::HasOtherOverlay() {
    if (!root_) return false;
    wui::OverlayLayer* layer = CurrentOverlay();
    return layer != nullptr && layer != slash_.get();
}

void JmarkHost::ShowToolTip(std::wstring text, wui::Point anchor) {
    HideToolTip();
    if (text.empty()) return;
    pendingTipText_ = std::move(text);
    pendingTipAnchor_ = anchor;
    tipDeadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(450);
    tipPending_ = true;
}

void JmarkHost::HideToolTip() {
    tipPending_ = false;
    pendingTipText_.clear();
    if (!tooltip_) return;
    tooltip_.reset();
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void JmarkHost::ShowConfirm(const std::wstring& title, const std::wstring& message,
                            const std::vector<std::wstring>& buttons,
                            std::function<void(int)> onResult) {
    if (!root_) return;
    HideToolTip();
    menu_.reset();
    ResetSlashMenu();
    // The first button is the accent one and the last is the quiet one, so Escape
    // reports the cancel index exactly like the dialog this replaced did.
    std::vector<wui::DialogButton> dialogButtons;
    dialogButtons.reserve(buttons.size());
    for (size_t i = 0; i < buttons.size(); ++i) {
        wui::DialogButton button;
        button.text = buttons[i];
        button.result = static_cast<int>(i);
        button.isDefault = i == 0;
        button.isCancel = i + 1 == buttons.size();
        dialogButtons.push_back(std::move(button));
    }
    confirm_ = wui::MakeDialogLayer(title, message, std::move(dialogButtons),
                                    std::move(onResult), nullptr);
    const auto b = root_->Bounds();
    wui::PrepareDialogLayerSizing(confirm_.get(), wui::Size{b.w, b.h});
    root_->SetOverlay(confirm_.get());
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void JmarkHost::ShowAbout(const std::wstring& version) {
    if (!root_) return;
    HideToolTip();
    menu_.reset();
    confirm_.reset();
    help_.reset();
    ResetSlashMenu();
    about_ = std::make_unique<AboutLayer>(version);
    about_->OnOpenWebsite = []() {
        ShellExecuteW(nullptr, L"open", L"https://www.emsoro.cn", nullptr, nullptr,
                      SW_SHOWNORMAL);
    };
    about_->OnDownloadUpdate = [](const std::wstring& url) {
        if (!url.empty()) {
            ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    };
    about_->SetBounds(root_->Bounds());
    root_->SetOverlay(about_.get());
    InvalidateRect(hwnd_, nullptr, FALSE);

    // Kick off the update check in the background; the card paints "正在检查更新…"
    // until OnFrame picks up the result.
    auto probe = std::make_shared<AboutProbe>();
    aboutProbe_ = probe;
    std::thread([probe, version]() {
        const int length = ::WideCharToMultiByte(CP_UTF8, 0, version.c_str(),
                                                 static_cast<int>(version.size()), nullptr, 0,
                                                 nullptr, nullptr);
        std::string narrow(static_cast<std::size_t>(length > 0 ? length : 0), '\0');
        if (length > 0) {
            ::WideCharToMultiByte(CP_UTF8, 0, version.c_str(), static_cast<int>(version.size()),
                                  narrow.data(), length, nullptr, nullptr);
        }
        probe->result = update::CheckAppUpdate(update::SelfAppId(), narrow);
        probe->done.store(true, std::memory_order_release);
    }).detach();
}

void JmarkHost::ShowSyntaxHelp() {
    if (!root_) return;
    HideToolTip();
    menu_.reset();
    confirm_.reset();
    about_.reset();
    ResetSlashMenu();
    help_ = std::make_unique<HelpLayer>(HelpLayer::Page::Syntax);
    help_->SetBounds(root_->Bounds());
    root_->SetOverlay(help_.get());
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void JmarkHost::ShowShortcuts() {
    if (!root_) return;
    HideToolTip();
    menu_.reset();
    confirm_.reset();
    about_.reset();
    ResetSlashMenu();
    help_ = std::make_unique<HelpLayer>(HelpLayer::Page::Shortcuts);
    help_->SetBounds(root_->Bounds());
    root_->SetOverlay(help_.get());
    InvalidateRect(hwnd_, nullptr, FALSE);
}

wui::Widget* JmarkHost::Hit(int x, int y) const {
    return root_ ? root_->HitTest(Local(x, y)) : nullptr;
}

void JmarkHost::SetFocus(wui::Widget* target) {
    auto previous = focused_.lock();
    if (previous.get() == target) return;
    // Commit an in-place sidebar edit when focus moves elsewhere (e.g. the user
    // clicks into the editor); otherwise the edit would stay open unfocused.
    if (auto* sb = dynamic_cast<SidebarWidget*>(previous.get())) {
        if (sb->InlineEditing()) sb->FinishInlineEdit(true);
    }
    if (previous) previous->SetFocused(false);
    focused_ = Track(target);
    if (target) target->SetFocused(true);
}

void JmarkHost::UpdateHover(int x, int y) {
    wui::Widget* target = Hit(x, y);
    auto previous = hovered_.lock();
    if (previous.get() == target) {
        if (target && target->Hovered()) target->OnPointerMove(target->ToLocal(Local(x, y)));
        return;
    }
    if (previous) previous->OnPointerLeave();
    hovered_ = Track(target);
    if (auto now = hovered_.lock()) now->OnPointerEnter();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void JmarkHost::DispatchPointer(UINT msg, int x, int y) {
    if (msg == WM_LBUTTONDOWN) {
        HideToolTip();
        PrepareOverlay();
        if (auto* layer = CurrentOverlay()) {
            if (layer->OnPointerDown(Local(x, y))) { InvalidateRect(hwnd_, nullptr, FALSE); return; }
        }
        wui::Widget* target = Hit(x, y);
        wui::Widget* focusTarget = nullptr;
        for (auto* w = target; w; w = w->Parent()) {
            if (w->Focusable()) { focusTarget = w; break; }
        }
        SetFocus(focusTarget);
        pressed_ = Track(target);
        if (target) target->OnPointerDown(target->ToLocal(Local(x, y)));
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (msg == WM_LBUTTONUP) {
        ReleaseCapture();
        if (auto* layer = CurrentOverlay()) {
            layer->OnPointerUp(Local(x, y));
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (auto pressed = pressed_.lock()) {
            pressed->OnPointerUp(pressed->ToLocal(Local(x, y)));
            pressed_.reset();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (msg == WM_MOUSEMOVE) {
        if (!tracking_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            tracking_ = true;
        }
        if (auto* layer = CurrentOverlay()) {
            layer->OnPointerMove(Local(x, y));
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (auto pressed = pressed_.lock()) {
            pressed->OnPointerMove(pressed->ToLocal(Local(x, y)));
        }
        UpdateHover(x, y);
    }
}

bool JmarkHost::DispatchKey(int vk, int modifiers) {
    PrepareOverlay();
    const auto focusedWidget = focused_.lock();
    const bool imeBusy = focusedWidget && focusedWidget->Composing();
    if (auto* layer = CurrentOverlay()) {
        const bool imeKeyForSlash = imeBusy && dynamic_cast<SlashMenuLayer*>(layer) != nullptr;
        if (!imeKeyForSlash && layer->OnKeyDown(vk, modifiers)) {
            InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
    }
    // IME owns the keyboard while composing; a chord must never steal a key
    // from candidate selection.
    auto focused = focused_.lock();
    if (focused && focused->Composing()) return false;

    const auto now = std::chrono::steady_clock::now();
    auto runActions = [&](std::vector<ShortcutTable::Action>& actions) {
        if (actions.empty()) return false;
        for (auto& action : actions) action();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    };
    // Priority bindings (Ctrl+Shift+V, Ctrl+K V) are offered before the focused
    // widget: the source editor would otherwise interpret Ctrl+Shift+V as a
    // plain Ctrl+V paste.
    std::vector<ShortcutTable::Action> fired;
    if (app_->shortcuts.OnPriorityKeyDown(vk, modifiers, now, fired)) {
        return runActions(fired);
    }
    if (focused && focused->OnKeyDown(vk, modifiers)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    fired.clear();
    if (app_->shortcuts.OnKeyDown(vk, modifiers, now, fired)) return runActions(fired);
    return false;
}

void JmarkHost::Minimize() { ShowWindow(hwnd_, SW_MINIMIZE); }

void JmarkHost::ApplyWindowCorners() {
    if (!hwnd_) return;
    const DWORD corner = IsZoomed(hwnd_) ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
}

void JmarkHost::ToggleMaximize() {
    if (IsZoomed(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    else ShowWindow(hwnd_, SW_MAXIMIZE);
    ApplyWindowCorners();
}
void JmarkHost::CloseWindow() { PostMessageW(hwnd_, WM_CLOSE, 0, 0); }
void JmarkHost::FocusWidget(wui::Widget* target) { SetFocus(target); }

void JmarkHost::SetInitialPlacement(int x, int y, int w, int h, bool maximized) {
    initX_ = x;
    initY_ = y;
    initW_ = w;
    initH_ = h;
    initMax_ = maximized;
    hasPlacement_ = w > 0 && h > 0;
}

void JmarkHost::GetWindowFrame(int& x, int& y, int& w, int& h, bool& maximized) const {
    x = y = w = h = 0;
    maximized = false;
    if (!hwnd_) return;
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd_, &wp)) return;
    x = wp.rcNormalPosition.left;
    y = wp.rcNormalPosition.top;
    w = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
    h = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
    maximized = wp.showCmd == SW_SHOWMAXIMIZED || IsZoomed(hwnd_) != FALSE;
}

LRESULT CALLBACK JmarkHost::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    JmarkHost* self = instance_;
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    // No C++ exception may unwind through DispatchMessageW: that terminates the
    // process. Every message handler (timer frame, input, commands) runs under
    // this boundary; stack overflows are prevented at their recursive sites.
    try {
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, 1, 16, nullptr);
        wui::TextInputSystem::Set(wui::CreateWin32TextInputService(hwnd));
        return 0;

    case WM_DROPFILES: {
        const HDROP drop = reinterpret_cast<HDROP>(wp);
        wchar_t path[MAX_PATH]{};
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        if (count > 0 && DragQueryFileW(drop, 0, path, MAX_PATH) > 0 &&
            self->options_.onDropFile) {
            self->options_.onDropFile(std::wstring(path));
        }
        DragFinish(drop);
        return 0;
    }

    case WM_TIMER: {
        static LARGE_INTEGER last{}, freq{};
        if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        float dt = 1.0f / 60.0f;
        if (last.QuadPart && freq.QuadPart) {
            dt = static_cast<float>(static_cast<double>(now.QuadPart - last.QuadPart) /
                                    static_cast<double>(freq.QuadPart));
            dt = std::clamp(dt, 0.0f, 0.1f);
        }
        last = now;
        self->OnFrame(dt);
        return 0;
    }

    case WM_NCCALCSIZE:
        // Client area covers the whole window; the title bar is drawn by Widgets.
        return 0;

    case WM_NCHITTEST: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        POINT pt{x, y};
        ScreenToClient(hwnd, &pt);
        if (auto* root = dynamic_cast<RootWidget*>(self->root_.get())) {
            if (pt.y >= 0 && pt.y / self->scale_ <= kTitleHeight &&
                root->IsCaptionPoint(pt.x / self->scale_, pt.y / self->scale_)) {
                return HTCAPTION;
            }
        }
        RECT rc{};
        GetWindowRect(hwnd, &rc);
        const int border = static_cast<int>(4 * self->scale_);
        if (x <= rc.left + border) return y <= rc.top + border ? HTTOPLEFT :
            (y >= rc.bottom - border ? HTBOTTOMLEFT : HTLEFT);
        if (x >= rc.right - border) return y <= rc.top + border ? HTTOPRIGHT :
            (y >= rc.bottom - border ? HTBOTTOMRIGHT : HTRIGHT);
        if (y <= rc.top + border) return HTTOP;
        if (y >= rc.bottom - border) return HTBOTTOM;
        return HTCLIENT;
    }

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        MONITORINFO mi{sizeof(mi)};
        MONITORINFO primary{sizeof(primary)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi) &&
            GetMonitorInfoW(MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY), &primary)) {
            // ptMaxPosition is relative to the PRIMARY monitor; Windows maps it
            // onto the owning monitor. Feeding absolute rcWork coordinates here
            // double-counts the monitor offset on a secondary display.
            mmi->ptMaxPosition.x = primary.rcMonitor.left + mi.rcWork.left - mi.rcMonitor.left;
            mmi->ptMaxPosition.y = primary.rcMonitor.top + mi.rcWork.top - mi.rcMonitor.top;
            mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
            mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            mmi->ptMaxTrackSize = mmi->ptMaxSize;
        }
        return 0;
    }

    case WM_DPICHANGED: {
        self->scale_ = static_cast<float>(HIWORD(wp)) / 96.0f;
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        // The suggested rect is for the restored state; applying it while
        // maximized clears WS_MAXIMIZE. Let WM_GETMINMAXINFO size the maximized
        // window on its new monitor instead.
        if (suggested && !IsZoomed(hwnd)) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (self->app_->target) {
            self->app_->target->SetDpi(static_cast<float>(HIWORD(wp)), static_cast<float>(HIWORD(wp)));
            self->app_->brushes.clear();
            self->app_->formats.clear();
        }
        if (self->root_) self->root_->Invalidate(wui::AffectsMeasure | wui::AffectsRender);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_SIZE:
        self->HideToolTip();
        self->ApplyWindowCorners();
        if (self->app_->target) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            self->app_->target->Resize(D2D1::SizeU(
                static_cast<UINT32>(rc.right - rc.left), static_cast<UINT32>(rc.bottom - rc.top)));
            self->app_->brushes.clear();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        try {
            self->Paint();
        } catch (...) {
            OutputDebugStringW(L"JmarkHost::WM_PAINT swallowed an exception\n");
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
        self->DispatchPointer(msg, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;

    case WM_RBUTTONDOWN: {
        // Mouse-message lParam is already client-relative; converting it again
        // shifts the hit test by the window origin and silently drops every
        // context menu whenever the window is not at (0, 0).
        self->HideToolTip();
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        wui::Widget* target = self->Hit(x, y);
        if (auto* sidebar = dynamic_cast<SidebarWidget*>(target)) {
            sidebar->OnContextMenu(self->Local(x, y));
            return 0;
        }
        // The editor surfaces share the same right-click insert menu.
        if (auto* bar = dynamic_cast<TabBarWidget*>(target)) {
            bar->OnContextMenu(self->Local(x, y));
            return 0;
        }
        if (auto* source = dynamic_cast<SourceEditorWidget*>(target)) {
            source->OnContextMenu(self->Local(x, y));
            return 0;
        }
        if (auto* preview = dynamic_cast<PreviewWidget*>(target)) {
            preview->OnContextMenu(self->Local(x, y));
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        if (auto* root = dynamic_cast<RootWidget*>(self->root_.get())) {
            if (pt.y >= 0 && pt.y / self->scale_ <= kTitleHeight &&
                root->IsCaptionPoint(pt.x / self->scale_, pt.y / self->scale_)) {
                self->ToggleMaximize();
                return 0;
            }
        }
        // A quick second press on the bottom-left 源码/预览 chip arrives as
        // WM_LBUTTONDBLCLK; forward it so all three metrics states stay clickable
        // without waiting for the double-click timeout.
        if (auto* w = self->Hit(pt.x, pt.y)) {
            if (dynamic_cast<StatusBarWidget*>(w)) {
                self->DispatchPointer(WM_LBUTTONDOWN, pt.x, pt.y);
                self->DispatchPointer(WM_LBUTTONUP, pt.x, pt.y);
            }
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        self->tracking_ = false;
        self->HideToolTip();
        if (self->themePicker_ && self->themePicker_->Active()) {
            self->themePicker_->OnPointerMove(wui::Point{-10000.0f, -10000.0f});
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        self->UpdateHover(-10000, -10000);
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            auto pressed = self->pressed_.lock();
            auto hovered = self->hovered_.lock();
            wui::Widget* target = pressed ? pressed.get() : hovered.get();
            if (dynamic_cast<SplitterWidget*>(target)) {
                SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
                return TRUE;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        wui::Widget* target = self->Hit(pt.x, pt.y);
        if (!target) target = self->root_.get();
        const int notches = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
        // Wheel over the theme swatch studio must not scroll/zoom the document.
        if (self->IsThemePickerOpen()) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        // Wheel over the slash command card scrolls its list, not the document.
        if (self->IsSlashMenuOpen() &&
            self->slash_->ContainsPoint(self->Local(pt.x, pt.y))) {
            self->slash_->OnWheel(static_cast<float>(notches) * 3.0f);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        // Ctrl + wheel over either text surface changes the font size instead
        // of scrolling; other wheels and targets keep the normal behaviour.
        if ((GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) && self->options_.onFontZoom &&
            (dynamic_cast<SourceEditorWidget*>(target) ||
             dynamic_cast<PreviewWidget*>(target))) {
            self->options_.onFontZoom(static_cast<float>(notches));
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (target && target->OnPointerWheel(static_cast<float>(notches) * 3.0f)) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_KEYDOWN: {
        const int vk = static_cast<int>(wp);
        const int mods = Modifiers();
        self->suppressChar_ = false;
        self->PrepareOverlay();
        auto focusedNow = self->focused_.lock();
        const bool imeBusy = focusedNow && focusedNow->Composing();
        if (auto* layer = self->CurrentOverlay()) {
            // During IME composition Enter/Up/Down/Esc belong to the candidate
            // window, not the slash popup.
            const bool imeKeyForSlash =
                imeBusy && dynamic_cast<SlashMenuLayer*>(layer) != nullptr;
            if (!imeKeyForSlash && layer->OnKeyDown(vk, mods)) {
                self->suppressChar_ = HasCharPartner(vk, mods);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        auto focused = self->focused_.lock();
        if (focused && focused->Composing()) return DefWindowProcW(hwnd, msg, wp, lp);
        if (self->DispatchKey(vk, mods)) {
            self->suppressChar_ = HasCharPartner(vk, mods);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_CHAR: {
        if (self->suppressChar_) {
            self->suppressChar_ = false;
            return 0; // partner of a consumed keydown (e.g. Ctrl+K then V)
        }
        auto focused = self->focused_.lock();
        if (focused && !focused->Composing() && focused->OnChar(static_cast<wchar_t>(wp))) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    case WM_IME_STARTCOMPOSITION: {
        if (self->composition_) return 0;
        self->composition_ = true;
        if (auto focused = self->focused_.lock()) {
            if (auto* input = wui::TextInputSystem::Get()) {
                input->MoveCandidateWindow(focused->ImeCaret());
            }
        }
        return 0;
    }

    case WM_IME_COMPOSITION: {
        auto focused = self->focused_.lock();
        if (lp & GCS_RESULTSTR) {
            std::wstring text = ReadImeString(hwnd, GCS_RESULTSTR);
            if (focused) focused->CommitComposition(text);
            self->composition_ = false;
        } else if (lp & GCS_COMPSTR) {
            std::wstring text = ReadImeString(hwnd, GCS_COMPSTR);
            if (focused) focused->SetComposition(text);
        }
        // Position after SetComposition so ImeCaret() sees the latest preview.
        if (focused) {
            if (auto* input = wui::TextInputSystem::Get()) {
                input->MoveCandidateWindow(focused->ImeCaret());
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_IME_ENDCOMPOSITION: {
        auto focused = self->focused_.lock();
        if (focused && focused->Composing()) focused->CancelComposition();
        self->composition_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_CLOSE:
        if (self->options_.onClosing && !self->options_.onClosing()) return 0;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
    } catch (...) {
        OutputDebugStringW(L"JmarkHost::WndProc swallowed an exception\n");
        return 0;
    }
}

} // namespace jrim
