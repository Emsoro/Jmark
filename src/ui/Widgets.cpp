// SPDX-License-Identifier: MIT
#include "Widgets.h"

#include <windows.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#undef DrawText

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <limits>
#include <sstream>

#include "Core.h"
#include "Highlight.h"
#include "Inline.h"
#include "Image.h"
#include "MathRender.h"
#include "Mermaid.h"
#include "Table.h"
#include "Theme.h"

namespace jrim {
namespace {

constexpr float kTitleH = kTitleHeight;
constexpr float kSidebarW = 260.0f;
constexpr float kWinButtonW = 32.0f;
constexpr float kWindowButtonsSpan = kWinButtonW * 3.0f;
// The status strip is packed left to right: mark, wordmark, fold chevron,
// menus, then right-aligned metrics, with the 源码/预览 chip pinned to the far
// bottom-right corner. The chip never moves when menus fold or metrics change.
constexpr float kChipW = 46.0f;
constexpr float kChipGap = 10.0f;
constexpr float kMenuStart = 116.0f;
constexpr float kMenuStep = 54.0f;
constexpr float kMenuWidth = 44.0f;
constexpr float kMenuToggleX = 88.0f;
constexpr float kMenuToggleW = 20.0f;
// The mark's cell in the status strip; also its click target, which spins it.
constexpr float kLogoX = 8.0f;
constexpr float kLogoY = 9.0f;
constexpr float kModeButtonW = 34.0f;
constexpr float kModeButtonGap = 8.0f;
constexpr float kHeaderChromeW = kWindowButtonsSpan + kModeButtonW +
                                 kModeButtonGap * 2.0f;
constexpr float kScrollbarW = 10.0f;
// Soft-wrapping a huge document up front measures every glyph and blocks the
// first paint for seconds. Past this size the source view maps one visual row
// per source line; the visible rows are still measured lazily while painting.
constexpr size_t kLargeDocWrapBytes = 16u * 1024u * 1024u;
constexpr size_t kLargeDocWrapLines = 200'000;
constexpr float kA4ContentW = 820.0f; // ~210 mm at 96 DPI; no paper chrome, just the column width
constexpr float kToolH = 0.0f; // toolbar commands now live in the menus
constexpr float kStatusH = 42.0f;
constexpr float kPreviewTopPad = 10.0f;

// Measures a block's painted height without emitting any draw commands. Used
// to converge row heights for rows that are currently below the viewport.
class NullPaintContext final : public wui::PaintCtx {
public:
    void FillRect(const wui::Rect&, const wui::Color&) override {}
    void FillRoundRect(const wui::Rect&, float, const wui::Color&) override {}
    void StrokeRect(const wui::Rect&, const wui::Color&, float, float) override {}
    void FillEllipse(const wui::Rect&, const wui::Color&) override {}
    void DrawLine(const wui::Point&, const wui::Point&, const wui::Color&, float) override {}
    void DrawBitmap(const wui::Bitmap*, const wui::Rect&, const wui::Rect*) override {}
    void DrawText(const std::wstring&, const wui::Rect&, const wui::Color&, float, int,
                  wui::TextAlign, const std::wstring&, bool) override {}
    void PushClip(const wui::Rect&) override {}
    void PopClip() override {}
};
// Typography is scaled from a 16 DIP body base (kBodySize); other sizes track
// it proportionally so the whole preview stays balanced when zoomed.
constexpr float kMonoSize = 15.0f;
constexpr float kBodySize = 16.0f;
constexpr float kTableRowH = 46.0f;
constexpr float kTableCellSize = 16.0f;
constexpr float kTableCellPadX = 16.0f;
constexpr float kTableCellLineH = kTableCellSize * 1.85f;
constexpr float kTableCellPadY = 10.0f;
constexpr float kQuoteIndentStep = 16.0f;
constexpr float kQuoteBarW = 3.0f;
constexpr float kQuoteTextGap = 14.0f;
constexpr float kQuoteMinBarH = 30.0f;
constexpr float kQuoteGroupGap = 9.0f;
const std::wstring kMono = L"Consolas";
const std::wstring kMath = L"Cambria Math";
// Prose / heading / list / quote / table font preference. DirectWrite silently
// substitutes a missing family instead of failing, so probe the installed font
// collection and pick the first available one. The last entry falls back to the
// Windows system UI font.
const std::wstring& BodyFontFamily() {
    static const std::wstring family = []() -> std::wstring {
        // Preferred reading families, most wanted first.
        const wchar_t* preferred[] = {L"PingFang SC", L"MiSans",
                                      L"DengXian", L"Segoe UI",
                                      L"Microsoft YaHei UI"};
        IDWriteFactory* dwrite = nullptr;
        if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                          __uuidof(IDWriteFactory),
                                          reinterpret_cast<IUnknown**>(&dwrite)))) {
            IDWriteFontCollection* collection = nullptr;
            if (SUCCEEDED(dwrite->GetSystemFontCollection(&collection, FALSE))) {
                for (const wchar_t* candidate : preferred) {
                    UINT32 index = 0;
                    BOOL exists = FALSE;
                    if (SUCCEEDED(collection->FindFamilyName(candidate, &index, &exists)) && exists) {
                        std::wstring resolved = candidate;
                        IDWriteFontFamily* ff = nullptr;
                        if (SUCCEEDED(collection->GetFontFamily(index, &ff))) {
                            IDWriteLocalizedStrings* names = nullptr;
                            if (SUCCEEDED(ff->GetFamilyNames(&names))) {
                                UINT32 length = 0;
                                if (SUCCEEDED(names->GetStringLength(0, &length))) {
                                    std::wstring actual(length + 1, L'\0');
                                    if (SUCCEEDED(names->GetString(0, actual.data(), length + 1))) {
                                        actual.resize(length);
                                        resolved = std::move(actual);
                                    }
                                }
                                names->Release();
                            }
                            ff->Release();
                        }
                        collection->Release();
                        dwrite->Release();
                        return resolved;
                    }
                }
                collection->Release();
            }
            dwrite->Release();
        }
        // Last resort: whatever the OS uses for its own title / UI text.
        LOGFONTW lf{};
        if (SystemParametersInfoW(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0) &&
            lf.lfFaceName[0] != L'\0') {
            return lf.lfFaceName;
        }
        return L"";
    }();
    return family;
}
const std::wstring kUi = BodyFontFamily();

bool ActiveMatchRange(const AppState& state, size_t& begin, size_t& end) {
    if (state.findHit == 0 || state.findHit > state.findMatches.size()) return false;
    const auto& m = state.findMatches[state.findHit - 1];
    begin = m.first;
    end = m.first + m.second;
    return end > begin;
}

// Closing punctuation should never start a visual row.
constexpr wchar_t kNoStart[] = L"、。，．！？；：）」』】》〉…—”’,.;:!?)]}";
// Opening brackets / quotes must not be left dangling at the end of a line
// (CSS line-break / kinsoku shori, as Obsidian does).
constexpr wchar_t kNoEnd[] = L"（「『【《“‘([{";

// 21 = 分栏按钮; it sits left of the window buttons.
float ModeButtonX(float windowWidth) {
    return windowWidth - kWindowButtonsSpan - kModeButtonW - kModeButtonGap;
}

// The title mark ships inside the executable: the bytes come from RCDATA (see
// src/app.rc) and WIC decodes them in memory, so a released Jmark.exe runs with
// no image file beside it.
constexpr int kTitleIconResource = 101;

std::shared_ptr<const wui::Bitmap> LoadEmbeddedBitmap(int id) {
    const HINSTANCE module = GetModuleHandleW(nullptr);
    const HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!found) return nullptr;
    const DWORD bytes = SizeofResource(module, found);
    HGLOBAL handle = LoadResource(module, found);
    const void* data = handle ? LockResource(handle) : nullptr;
    if (!data || bytes == 0) return nullptr;

    // WIC wants a stream, so the resource is copied into an HGLOBAL that the
    // stream owns and frees on release.
    HGLOBAL copy = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!copy) return nullptr;
    if (void* dst = GlobalLock(copy)) {
        memcpy(dst, data, bytes);
        GlobalUnlock(copy);
    }
    Microsoft::WRL::ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(copy, TRUE, stream.GetAddressOf()))) {
        GlobalFree(copy);
        return nullptr;
    }

    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf())))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr,
                                                WICDecodeMetadataCacheOnDemand,
                                                decoder.GetAddressOf()))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return nullptr;
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(converter.GetAddressOf()))) return nullptr;
    // 32bppBGRA lands on the painter's 0xAARRGGBB word with a channel swap.
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }
    UINT w = 0;
    UINT h = 0;
    if (FAILED(converter->GetSize(&w, &h)) || w == 0 || h == 0) return nullptr;
    auto bitmap = std::make_shared<wui::Bitmap>();
    bitmap->width = static_cast<int>(w);
    bitmap->height = static_cast<int>(h);
    bitmap->pixels.resize(static_cast<size_t>(w) * h);
    if (FAILED(converter->CopyPixels(nullptr, w * 4, w * 4 * h,
                                     reinterpret_cast<BYTE*>(bitmap->pixels.data())))) {
        return nullptr;
    }
    return bitmap;
}

wui::Color Token(wui::Token t) {
    wui::Color c{};
    c.a = 1.0f;
    c.token = t;
    return c;
}

// Frame with a side bar: a narrow bar means the directory is collapsed, a wide
// one means it is expanded. Shared by the tab strip and the directory panel.
void DrawSidebarToggle(wui::PaintCtx& ctx, const wui::Rect& r,
                       bool expanded, bool hot) {
    if (hot) ctx.FillRoundRect(r, 5.0f, Token(wui::Token::ControlFillHover));
    const wui::Color ink = Token(hot ? wui::Token::TextPrimary
                                     : wui::Token::TextSecondary);
    const wui::Rect frame{r.x + 6.0f, r.y + 6.0f, r.w - 12.0f, r.h - 12.0f};
    ctx.StrokeRect(frame, ink, 1.2f, 2.0f);
    const float barW = expanded ? 8.0f : 3.0f;
    ctx.FillRoundRect(wui::Rect{frame.x + 3.0f, frame.y + 2.0f,
                                barW, frame.h - 4.0f}, 1.5f, ink);
}

wui::Color Fixed(float r, float g, float b, float a = 1.0f) {
    return wui::Color{r, g, b, a, wui::Token::None};
}

constexpr float kTabTopRadius = 9.0f;
// Obsidian-style tab strip: the selected tab flares outward at its bottom
// corners; the gap between tabs is half the flare so neighbouring tabs sit
// close while the flare still reads clearly.
constexpr float kTabFlare = 8.0f;
constexpr float kTabGap = kTabFlare * 0.5f;

struct ScrollGeom {
    wui::Rect track{};
    wui::Rect thumb{};
    float max = 0.0f;
};

ScrollGeom ScrollGeomFor(const wui::Rect& b, float scroll, float contentH) {
    ScrollGeom g;
    g.track = wui::Rect{b.Right() - kScrollbarW, b.y, kScrollbarW, b.h};
    g.max = std::max(0.0f, contentH - b.h);
    const float thumbH = contentH > b.h
        ? std::max(24.0f, b.h * b.h / contentH)
        : b.h;
    const float ratio = g.max > 0.0f ? std::clamp(scroll / g.max, 0.0f, 1.0f) : 0.0f;
    const float y = g.track.y + (b.h - thumbH) * ratio;
    g.thumb = wui::Rect{g.track.x + 2.0f, y, kScrollbarW - 4.0f, thumbH};
    return g;
}

bool InScrollbar(const wui::Rect& b, const wui::Point& p, float contentH) {
    if (contentH <= b.h) return false; // nothing to scroll, nothing to hit
    return p.x >= b.Right() - kScrollbarW && p.x < b.Right() &&
           p.y >= b.y && p.y < b.Bottom();
}

void PaintScrollbar(wui::PaintCtx& ctx, const wui::Rect& b, float scroll,
                    float contentH, bool dragging) {
    // Only show the bar when the content actually overflows the viewport.
    if (contentH <= b.h) return;
    const ScrollGeom g = ScrollGeomFor(b, scroll, contentH);
    ctx.FillRect(g.track, Token(wui::Token::ControlFill));
    ctx.FillRoundRect(g.thumb, 3.0f,
                      dragging ? Token(wui::Token::Accent) : Token(wui::Token::TextDisabled));
}

// Syntax colours come from each theme's --syntax-* variables in the first
// edition; 素白 uses a Word-like neutral white page with standard code ink.
wui::Color SyntaxColor(TokKind k, Theme theme) {
    const auto pick = [k](unsigned keyword, unsigned type, unsigned number,
                          unsigned string, unsigned comment, unsigned function,
                          unsigned preproc) -> wui::Color {
        switch (k) {
            case TokKind::Keyword:  return Rgb(keyword);
            case TokKind::Type:     return Rgb(type);
            case TokKind::Number:   return Rgb(number);
            case TokKind::String:   return Rgb(string);
            case TokKind::Comment:  return Rgb(comment);
            case TokKind::Function: return Rgb(function);
            case TokKind::Preproc:  return Rgb(preproc);
            default:                return Token(wui::Token::TextPrimary);
        }
    };
    switch (theme) {
        case Theme::Bloom:  return pick(0xA61E5A, 0x1C64B0, 0x6D4FC4,
                                        0x1F6F5C, 0x7F6775, 0x96543C, 0x5C4652);
        case Theme::Lilac:  return pick(0x6B21C8, 0x2C5BD8, 0xA61E5A,
                                        0x1F6F5C, 0x615B72, 0x96543C, 0x574F66);
        case Theme::Mocha:  return pick(0x8A3E22, 0x1C64B0, 0x6D4FC4,
                                        0x1F6F5C, 0x7A675A, 0x9A5B42, 0x5C4A3E);
        case Theme::Neon:   return pick(0x0B6BA8, 0x1F5BB5, 0x7A3FB8,
                                        0x187A50, 0x5E6E80, 0xA34700, 0x3E4C5C);
        case Theme::Paper:  return pick(0x2E7D5B, 0x2B6A8F, 0x8A6A32,
                                        0x3F7A4F, 0x7A857A, 0x6A5A3C, 0x8A5A3A);
        case Theme::EyeCare:return pick(0x0000FF, 0x267F99, 0x098658,
                                        0xA31515, 0x008000, 0x795E26, 0xAF00DB);
        case Theme::GoldPrint:
            // 耀金打印：关键字/数字用低饱和深金，字符串用柔和橄榄，注释中性浅灰。
            return pick(0x8A6D3B, 0x8A6D3B, 0x8A6D3B, 0x5F6B52,
                        0x9A968F, 0x6B6863, 0x8A6D3B);
        case Theme::Dark:
            // Obsidian keeps syntax inside the couture family: champagne,
            // antique gold and ivory, with comment greyed to a warm taupe.
            switch (k) {
                case TokKind::Keyword:  return Rgb(0xE0C9A6);
                case TokKind::Type:     return Rgb(0xCBB68F);
                case TokKind::Number:   return Rgb(0xD8B26A);
                case TokKind::String:   return Rgb(0xBFAE86);
                case TokKind::Comment:  return Rgb(0x8C7F68);
                case TokKind::Function: return Rgb(0xD6C29B);
                case TokKind::Preproc:  return Rgb(0xC79A6B);
                default:                return Token(wui::Token::TextPrimary);
            }
    }
    return Token(wui::Token::TextPrimary);
}

wui::Color CodeBlockBackground(Theme theme) {
    switch (theme) {
        case Theme::Bloom:   return Rgb(0xFFF0F5);
        case Theme::Lilac:   return Rgb(0xF5F1FE);
        case Theme::Mocha:   return Rgb(0xFBF2EA);
        case Theme::Neon:    return Rgb(0xF1F6FD);
        case Theme::EyeCare: return Rgb(0xF6F7F9);
        case Theme::Paper:   return Rgb(0xF6F8F3);
        case Theme::Dark:    return Rgb(0x211E19);
        case Theme::GoldPrint: return Rgb(0xF7F6F3);
    }
    return Rgb(0xF6F7F9);
}

wui::Color InlineCodeColor(Theme theme) {
    switch (theme) {
        case Theme::Bloom:   return Rgb(0xA61E5A);
        case Theme::Lilac:   return Rgb(0x6B21C8);
        case Theme::Mocha:   return Rgb(0x8A3E22);
        case Theme::Neon:    return Rgb(0x0B6BA8);
        case Theme::EyeCare: return Rgb(0x1F4E79);
        case Theme::Paper:   return Rgb(0x2E7D5B);
        case Theme::Dark:    return Rgb(0xE0C9A6);
        case Theme::GoldPrint: return Rgb(0x6B6863);
    }
    return Rgb(0x1F4E79);
}

// Soft tinted capsule behind an inline code span (and behind raw markup while
// the caret reveals it). Tint from the theme's code colour so it stays coherent
// across all seven palettes; alpha keeps the glyphs legible on top.
wui::Color InlineCodePillColor(Theme theme, bool revealed) {
    const wui::Color ink = InlineCodeColor(theme);
    const float alpha = revealed ? 0.14f : 0.10f;
    return Fixed(ink.r, ink.g, ink.b, alpha);
}

// DWrite reports a layout width with trailing whitespace trimmed, but the inline
// layout advances x by that width, so "word " would run straight into the next
// word. Measure a blank once per size/weight/family and add it back.
float SpaceAdvance(wui::ITextService& ts, float size, int weight, const std::wstring& family) {
    static std::unordered_map<std::wstring, float> cache;
    std::wstring key = std::to_wstring(static_cast<int>(size * 4.0f)) + L"/" +
                       std::to_wstring(weight) + L"/" + family;
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    const float width = ts.Measure(L"a a", size, weight, family).w -
                        ts.Measure(L"aa", size, weight, family).w;
    cache.emplace(std::move(key), width);
    return width;
}

float MeasureText(const std::wstring& text, float size, int weight, const std::wstring& family,
                  bool italic = false) {
    if (auto* ts = wui::TextSystem::Get()) {
        float width = ts->Measure(text, size, weight, family, italic).w;
        size_t end = text.size();
        while (end > 0 && text[end - 1] == L' ') --end;
        if (end < text.size()) {
            width += static_cast<float>(text.size() - end) * SpaceAdvance(*ts, size, weight, family);
        }
        return width;
    }
    return static_cast<float>(text.size()) * size * 0.56f;
}

// Per-character advance for the find / replace inputs. Measuring with a
// trailing sentinel keeps a lone space (trimmed from layout metrics) from
// reporting zero width, so selection bands and the caret land on real glyphs.
float FindFieldCharWidth(wchar_t ch) {
    const float tail = MeasureText(L"a", 12.5f, wui::WeightNormal, kUi);
    const float w = MeasureText(std::wstring(1, ch) + L"a", 12.5f,
                                wui::WeightNormal, kUi) - tail;
    return w > 0.0f ? w : 0.0f;
}

float FindFieldTextWidth(const std::wstring& text, size_t count) {
    count = std::min(count, text.size());
    float w = 0.0f;
    for (size_t i = 0; i < count; ++i) w += FindFieldCharWidth(text[i]);
    return w;
}

// Status counters change on every keystroke. Each number sits in a fixed-width
// slot so typing never makes the strip or the mode chip twitch, but the slot is
// filled with figure spaces (U+2007), not leading zeros: "1" stays "1".
std::wstring FixedSlot(long long value, size_t width) {
    if (value < 0) value = 0;
    const std::wstring digits = std::to_wstring(value);
    if (digits.size() >= width) return digits;
    constexpr wchar_t kFigureSpace = L'\u2007';
    constexpr float kSize = 11.5f;
    const float figureW =
        MeasureText(std::wstring(1, kFigureSpace), kSize, wui::WeightNormal, kUi);
    const float digitW = MeasureText(L"0", kSize, wui::WeightNormal, kUi);
    if (std::abs(figureW - digitW) < 0.5f) {
        return std::wstring(width - digits.size(), kFigureSpace) + digits;
    }
    // Font without a tabular figure space: pad with measured ordinary spaces to
    // the same width. Pick the closest fit so the slot still cannot jitter.
    const float target = digitW * static_cast<float>(width);
    size_t best = 0;
    float bestDiff = std::abs(target - MeasureText(digits, kSize, wui::WeightNormal, kUi));
    for (size_t n = 1; n <= width * 3; ++n) {
        const float w =
            MeasureText(std::wstring(n, L' ') + digits, kSize, wui::WeightNormal, kUi);
        const float diff = std::abs(target - w);
        if (diff < bestDiff) { bestDiff = diff; best = n; }
        if (w > target + digitW) break;
    }
    return std::wstring(best, L' ') + digits;
}

float UiLineHeight(float size) {
    if (auto* ts = wui::TextSystem::Get()) return ts->LineHeight(size, kUi);
    return size * 1.35f;
}

// Single-line fit for a fixed-pitch row: cut to `maxWidth` and finish with an
// ellipsis.
//
// DrawText draws inside a RECT, and the DWrite format it uses wraps by default --
// so a long heading in a 26 DIP row wrapped onto a second line and painted over the
// row below instead of being clipped. Every fixed-pitch list here (file tree,
// outline) has that shape, so the fit happens once, before painting.
std::wstring Ellipsize(const std::wstring& text, float size, int weight,
                       const std::wstring& family, float maxWidth) {
    if (maxWidth <= 0.0f) return std::wstring();
    if (MeasureText(text, size, weight, family) <= maxWidth) return text;
    const std::wstring ellipsis = L"…";
    if (MeasureText(ellipsis, size, weight, family) > maxWidth) return std::wstring();
    // Never cut between a high and a low surrogate: half an emoji renders as the
    // replacement box, which looks like a font problem rather than a truncation.
    const auto cut = [&text](size_t at) {
        if (at > 0 && at < text.size() && text[at - 1] >= 0xD800 && text[at - 1] <= 0xDBFF) --at;
        return at;
    };
    size_t lo = 0;
    size_t hi = text.size();
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (MeasureText(text.substr(0, cut(mid)) + ellipsis, size, weight, family) <= maxWidth) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    return text.substr(0, cut(lo)) + ellipsis;
}

// A heading block can linger for one frame after its marker is deleted. Validate
// against the current buffer before applying heading typography.
size_t SkipIndent(const std::string& line) {
    size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    return i;
}

bool IsAtxHeadingText(const std::string& line) {
    const size_t start = SkipIndent(line);
    if (start > 3) return false; // CommonMark: at most three leading spaces
    size_t i = start;
    while (i < line.size() && line[i] == '#') ++i;
    const size_t hashes = i - start;
    if (hashes < 1 || hashes > 6) return false;
    return i == line.size() || line[i] == ' ' || line[i] == '\t';
}

bool IsSetextText(const std::string& line) {
    const size_t start = SkipIndent(line);
    if (start >= line.size() || (line[start] != '=' && line[start] != '-')) return false;
    const char mark = line[start];
    size_t i = start;
    while (i < line.size() && line[i] == mark) ++i;
    if (i == start) return false;
    while (i < line.size() &&
           (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
    return i == line.size();
}

bool HeadingStyleValid(const AppState& state, const Block& block) {
    if (block.kind != BlockKind::Heading) return true;
    if (block.lineBegin >= state.buffer.LineCount()) return false;
    if (IsAtxHeadingText(state.buffer.Line(block.lineBegin))) return true;
    const size_t underline = block.lineEnd > block.lineBegin + 1 ? block.lineEnd - 1
                                                                 : state.buffer.LineCount();
    return underline < state.buffer.LineCount() &&
           IsSetextText(state.buffer.Line(underline));
}

// Heading typography mirrors VSCode's built-in Markdown preview (its
// markdown.css, body 14px / line-height 22px): h1 2em, h2 1.5em, h3 1.25em,
// h4 1em, h5 0.875em, h6 0.85em, all at weight 600. h1 and h2 also carry a
// hairline rule under a 0.3em pad. Keeping one table here means the painter
// and the caret/hit-test rows can never disagree about a heading's size.
// VSCode markdown.css em ratios (2 / 1.5 / 1.25 / 1 / 0.875 / 0.85) of the 16 DIP body.
constexpr float kHeadingSizes[7] = {16.0f, 32.0f, 24.0f, 20.0f, 16.0f, 14.0f, 13.6f};

float HeadingFontSize(int level) {
    if (level < 1) level = 1;
    if (level > 6) level = 6;
    return kHeadingSizes[level];
}

// "## Title ##" renders as "Title": CommonMark lets an ATX heading close with
// an optional run of '#' that is preceded by a space (or is the whole line).
std::wstring StripClosingHashes(std::wstring text) {
    const auto rtrim = [](std::wstring& s) {
        while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r')) {
            s.pop_back();
        }
    };
    rtrim(text);
    size_t hashes = 0;
    while (hashes < text.size() && text[text.size() - 1 - hashes] == L'#') ++hashes;
    if (hashes == 0) return text;
    const bool wholeLine = hashes == text.size();
    const bool spaced = !wholeLine && (text[text.size() - 1 - hashes] == L' ' ||
                                       text[text.size() - 1 - hashes] == L'\t');
    if (!wholeLine && !spaced) return text;
    text.erase(text.size() - hashes);
    rtrim(text);
    return text;
}

// Headings may be longer than the preview column; wrap by CJK character or
// ASCII word so the full title is visible instead of being clipped horizontally.
std::vector<std::wstring> WrapHeading(const std::wstring& text, float size, float maxW) {
    std::vector<std::wstring> lines;
    std::wstring current;
    size_t i = 0;
    while (i < text.size()) {
        const bool cjk = text[i] > 0x2E80;
        size_t j = i;
        if (cjk) {
            ++j;
        } else if (text[j] == L' ') {
            ++j;
        } else {
            while (j < text.size() && text[j] != L' ' && text[j] <= 0x2E80) ++j;
        }
        std::wstring chunk = text.substr(i, j - i);
        i = j;
        if (current.empty() && chunk == L" ") continue;
        if (!current.empty() &&
            MeasureText(current + chunk, size, wui::WeightSemiBold, kUi) > maxW) {
            lines.push_back(current);
            current.clear();
        }
        current += chunk;
    }
    if (!current.empty()) lines.push_back(current);
    if (lines.empty()) lines.push_back(L"");
    return lines;
}

std::wstring Widen(const std::string& s) { return wui::Utf8ToWide(s); }

std::string HtmlAttr(const std::string& s, const std::string& name) {
    size_t pos = 0;
    while ((pos = s.find(name, pos)) != std::string::npos) {
        size_t i = pos + name.size();
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size() || s[i] != '=') {
            pos += name.size();
            continue;
        }
        ++i;
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size()) return {};
        const char quote = s[i];
        if (quote == '"' || quote == '\'') {
            const size_t end = s.find(quote, i + 1);
            return end == std::string::npos ? std::string{} : s.substr(i + 1, end - i - 1);
        }
        size_t end = i;
        while (end < s.size() && !std::isspace(static_cast<unsigned char>(s[end])) &&
               s[end] != '>') ++end;
        return s.substr(i, end - i);
    }
    return {};
}

bool NextUtf8(const std::string& s, size_t& i, wchar_t& out);

size_t ByteOffsetForColumn(const std::string& line, size_t column) {
    size_t i = 0, n = 0;
    wchar_t ch = 0;
    while (i < line.size() && n < column) {
        if (!NextUtf8(line, i, ch)) break;
        ++n;
    }
    return i;
}

size_t ColumnForOffset(const std::string& line, size_t offset) {
    size_t i = 0, n = 0;
    wchar_t ch = 0;
    while (i < line.size() && i < offset) {
        if (!NextUtf8(line, i, ch)) break;
        ++n;
    }
    return n;
}

std::string ImageSource(const std::string& markup) {
    if (markup.find("<img") != std::string::npos) return HtmlAttr(markup, "src");
    const size_t alt = markup.find("![");
    if (alt == std::string::npos) return {};
    const size_t close = markup.find(']', alt + 2);
    const size_t paren = close == std::string::npos ? std::string::npos
                                                    : markup.find('(', close);
    const size_t end = paren == std::string::npos ? std::string::npos
                                                  : markup.find(')', paren);
    if (end == std::string::npos) return {};
    std::string src = markup.substr(paren + 1, end - paren - 1);
    const size_t space = src.find(' ');
    if (space != std::string::npos) src.resize(space);
    return src;
}

bool NextUtf8(const std::string& s, size_t& i, wchar_t& out) {
    if (i >= s.size()) return false;
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { out = static_cast<wchar_t>(c); ++i; return true; }
    if (c < 0xE0 && i + 1 < s.size()) {
        out = static_cast<wchar_t>(((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i+1]) & 0x3F));
        i += 2; return true;
    }
    if (c < 0xF0 && i + 2 < s.size()) {
        out = static_cast<wchar_t>(((c & 0x0F) << 12) |
              ((static_cast<unsigned char>(s[i+1]) & 0x3F) << 6) |
               (static_cast<unsigned char>(s[i+2]) & 0x3F));
        i += 3; return true;
    }
    if (i + 3 < s.size()) {
        const unsigned long cp = ((static_cast<unsigned long>(c & 0x07)) << 18) |
            ((static_cast<unsigned long>(static_cast<unsigned char>(s[i+1]) & 0x3F)) << 12) |
            ((static_cast<unsigned long>(static_cast<unsigned char>(s[i+2]) & 0x3F)) << 6) |
             (static_cast<unsigned long>(static_cast<unsigned char>(s[i+3]) & 0x3F));
        out = cp > 0xFFFF ? static_cast<wchar_t>(0xFFFD) : static_cast<wchar_t>(cp);
        i += 4; return true;
    }
    out = L'?'; ++i; return true;
}

struct TableCellSpan {
    size_t begin = 0;         // byte just after '|'
    size_t end = 0;           // byte at the closing '|' (or line end)
    size_t contentBegin = 0;  // first non-space byte
    size_t contentEnd = 0;    // one past last non-space byte
};

std::vector<TableCellSpan> TableCellSpans(const std::string& line) {
    std::vector<TableCellSpan> spans;
    const size_t first = line.find('|');
    if (first == std::string::npos) return spans;
    bool leadingBorder = true;
    for (size_t i = 0; i < first; ++i) {
        if (line[i] != ' ') { leadingBorder = false; break; }
    }
    size_t pos = leadingBorder ? first + 1 : 0; // text before a non-border pipe is cell 0
    while (pos <= line.size()) {
        const size_t bar = line.find('|', pos);
        const size_t end = bar == std::string::npos ? line.size() : bar;
        TableCellSpan span;
        span.begin = pos;
        span.end = end;
        size_t a = pos, b = end;
        while (a < b && line[a] == ' ') ++a;
        while (b > a && line[b - 1] == ' ') --b;
        span.contentBegin = a;
        span.contentEnd = b;
        spans.push_back(span);
        if (bar == std::string::npos || bar + 1 >= line.size()) break;
        pos = bar + 1;
    }
    return spans;
}

size_t TableSpanForOffset(const std::vector<TableCellSpan>& spans, size_t offset) {
    if (spans.empty()) return 0;
    for (size_t i = 0; i < spans.size(); ++i) {
        if (offset >= spans[i].begin && offset <= spans[i].end) return i;
    }
    size_t best = 0;
    for (size_t i = 0; i < spans.size(); ++i) {
        if (spans[i].begin <= offset) best = i;
    }
    return best;
}

// One glyph of a code source line, with its byte range in the UTF-8 line.
struct CodeGlyph {
    wchar_t ch = 0;
    size_t from = 0;
    size_t to = 0;
};

// One visual line after soft-wrapping a code source line, as glyph-index and
// byte ranges in the source line.
struct CodeWrapLine {
    size_t gBegin = 0;
    size_t gEnd = 0;
    size_t byteBegin = 0;
    size_t byteEnd = 0;
};

// UTF-8-safe prefix for pathological cells/lines. Cut on a code point start so
// the text conversion never starts with an orphan continuation byte.
std::string Utf8Prefix(const std::string& s, size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    size_t n = maxBytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return s.substr(0, n);
}

std::vector<CodeGlyph> CodeGlyphs(const std::string& line) {
    std::vector<CodeGlyph> out;
    for (size_t i = 0; i < line.size();) {
        wchar_t ch = 0;
        const size_t from = i;
        if (!NextUtf8(line, i, ch)) break;
        out.push_back({ch, from, i});
    }
    return out;
}

// Indented code blocks keep their leading columns in the source. The preview
// strips four of them (CommonMark strips up to four columns of indentation) so
// the code body lines up with fenced code. When the block lives inside a list
// item, the item's content column (listCol) is stripped as well, otherwise the
// code body would start listCol columns to the right of the item text.
size_t IndentedCodePrefix(const std::string& line, int listCol = 0) {
    const size_t limit = 4 + (listCol > 0 ? static_cast<size_t>(listCol) : 0);
    size_t i = 0;
    size_t cols = 0;
    while (i < line.size() && cols < limit) {
        if (line[i] == ' ') {
            ++cols;
            ++i;
        } else if (line[i] == '\t') {
            cols = (cols / 4 + 1) * 4;
            ++i;
        } else {
            break;
        }
    }
    return cols >= limit ? i : 0;
}

// Horizontal offset that lines a block up with the text column of the list
// item it belongs to (listCol > 0). Mirrors the list-item layout in PaintBlock:
// 20 DIP per nesting level plus the 22 DIP marker gutter. List items themselves
// draw their own marker gutter and return 0, so they are never shifted twice.
float ListContentIndent(const Block& block) {
    if (block.listCol <= 0) return 0.0f;
    if (block.kind == BlockKind::Bullet || block.kind == BlockKind::Ordered ||
        block.kind == BlockKind::Task) {
        return 0.0f;
    }
    return 20.0f * static_cast<float>(std::min(block.listLevel, 6)) + 22.0f;
}

// An indentation-only line under a list item has no Block of its own (blank
// lines are skipped by the parser), but it is the paragraph Typora leaves when
// Backspace removes an empty item's marker. Keep its caret aligned with the
// item's text column instead of jumping back to the left margin; a truly empty
// line (Enter exiting the list) stays at column 0.
float BlankListIndent(const AppState& state, size_t line) {
    const std::string text = state.buffer.Line(line);
    size_t spaces = 0;
    while (spaces < text.size() && (text[spaces] == ' ' || text[spaces] == '\t')) ++spaces;
    if (spaces == 0 || spaces != text.size()) return 0.0f;
    for (size_t l = line; l-- > 0;) {
        const Block* b = state.doc.BlockForLine(l);
        if (!b) continue;
        if (b->listCol <= 0) return 0.0f;
        const int level = (b->kind == BlockKind::Bullet ||
                           b->kind == BlockKind::Ordered ||
                           b->kind == BlockKind::Task)
            ? b->level : b->listLevel;
        return 20.0f * static_cast<float>(std::min(level, 6)) + 22.0f;
    }
    return 0.0f;
}

// Width reserved at the top-right of a code box for the language pill and the
// "复制" button; the first wrapped line avoids it so text never paints over them.
float CodeTopButtonsWidth(const Block& block, float scale) {
    const float copyW = scale * 28.0f;
    if (!block.fenced) return copyW + scale * 8.0f; // indented code: copy only
    const std::wstring langCaption =
        (block.language.empty() ? std::wstring(L"纯文本") : Widen(block.language)) + L" ▾";
    const float tagSize = scale * 10.5f;
    const float tagW = MeasureText(langCaption, tagSize, wui::WeightNormal, kMono) +
                       scale * 14.0f;
    return tagW + scale * 4.0f + copyW + scale * 8.0f;
}

// kMono is monospace: measuring every growing prefix of a code line with DWrite
// made a 30,000-line code block take >6 seconds to lay out (O(chars^2) string
// copies plus one text layout per glyph). Cache the advance of each codepoint at
// a given size and accumulate widths instead; that preserves the exact break
// points while turning layout into O(chars) with at most a few hundred measures.
float MonoGlyphAdvance(wchar_t ch, float fontSize) {
    static std::unordered_map<uint64_t, float> cache;
    uint32_t bits = 0;
    std::memcpy(&bits, &fontSize, sizeof(bits));
    const uint64_t key = (static_cast<uint64_t>(bits) << 16) | static_cast<uint16_t>(ch);
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    const float base = MeasureText(L"a", fontSize, wui::WeightNormal, kMono);
    const float withCh = MeasureText(std::wstring(1, ch) + L"a", fontSize,
                                     wui::WeightNormal, kMono);
    const float advance = withCh > base ? withCh - base : base;
    if (cache.size() < 8192) cache.emplace(key, advance);
    return advance;
}

// Greedy character wrap in kMono, using the same per-glyph advances as the
// painter, the caret and the selection highlight so all three agree on the
// break points. `firstMaxW` narrows only the first visual line (to clear the
// top-right pills).
std::vector<CodeWrapLine> WrapCodeGlyphs(const std::vector<CodeGlyph>& glyphs,
                                         float fontSize, float maxW,
                                         float firstMaxW = 0.0f) {
    if (firstMaxW <= 0.0f) firstMaxW = maxW;
    std::vector<CodeWrapLine> out;
    bool hasCurrent = false;
    float currentW = 0.0f;
    size_t gBegin = 0;
    size_t lastEnd = 0;
    for (size_t g = 0; g < glyphs.size(); ++g) {
        const wchar_t ch = glyphs[g].ch;
        if (ch == L'\n' || ch == L'\r') continue;
        const float limit = out.empty() ? firstMaxW : maxW;
        const float chW = MonoGlyphAdvance(ch, fontSize);
        if (hasCurrent && g > gBegin && currentW + chW > limit) {
            out.push_back({gBegin, g, glyphs[gBegin].from, glyphs[g - 1].to});
            hasCurrent = false;
            currentW = 0.0f;
            gBegin = g;
        }
        hasCurrent = true;
        currentW += chW;
        lastEnd = glyphs[g].to;
    }
    if (hasCurrent) {
        out.push_back({gBegin, glyphs.size(), glyphs[gBegin].from, lastEnd});
    } else if (out.empty()) {
        out.push_back({0, 0, 0, 0});
    }
    return out;
}

// Per-line horizontal offset used by DrawText for centred / right-aligned cells.
float CellAlignOffset(int align, float cellW, float lineW) {
    if (align == 0) return std::max(0.0f, (cellW - lineW) * 0.5f);
    if (align == 1) return std::max(0.0f, cellW - lineW);
    return 0.0f;
}

void CollectFootnoteRefs(const std::string& text, std::vector<std::string>& labels) {
    size_t i = 0;
    while (i + 2 < text.size()) {
        if (text[i] == '[' && text[i + 1] == '^') {
            const size_t close = text.find(']', i + 2);
            if (close != std::string::npos && close > i + 2) {
                labels.push_back(text.substr(i + 2, close - i - 2));
                i = close + 1;
                continue;
            }
        }
        ++i;
    }
}

bool PositiveNumber(const std::string& text, size_t& value) {
    if (text.empty()) return false;
    value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + static_cast<size_t>(c - '0');
        if (value > 100000) return false;
    }
    return value > 0;
}

using Segment = InlineSpan;

struct RunLine {
    std::vector<std::pair<wui::Rect, std::wstring>> links;
};

// Break rule shared by the painter (DrawSegments) and the layout replay
// (LayoutWords) so hit-testing / selection always agree with the painted glyphs.
// Mirrors CSS `line-break: auto` / Obsidian: CJK breaks per character; Latin and
// numeric runs stay whole across spaces but may break after a soft delimiter, so
// `SourceEditor/Preview/FindBar` and `Widgets.h:82-145` wrap at `/ - . : , ;`
// instead of being split mid-word (`SourceEd` / `itor`, `W` / `idgets.h`).
constexpr wchar_t kSoftBreakAfter[] = L"/-.,:;";

struct InlineChunk {
    size_t end = 0;
    bool cjk = false;
};

// One soft-break unit: a single CJK glyph, a whitespace run, or a Latin run up
// to (and including) the next soft-break delimiter. Any chunk boundary is a
// legal wrap point, so greedy line filling just tries whole chunks first.
InlineChunk NextInlineChunk(const std::wstring& text, size_t i) {
    const wchar_t first = text[i];
    if (first > 0x2E80) return {i + 1, true};
    size_t j = i;
    if (first == L' ' || first == L'\t' || first == L'\r' || first == L'\n') {
        while (j < text.size() && (text[j] == L' ' || text[j] == L'\t' ||
                                   text[j] == L'\r' || text[j] == L'\n')) {
            ++j;
        }
        return {j, false};
    }
    while (j < text.size()) {
        const wchar_t c = text[j];
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c > 0x2E80) break;
        ++j;
        if (std::wcschr(kSoftBreakAfter, c) != nullptr) break;
    }
    return {j == i ? i + 1 : j, false};
}

// A single soft-break chunk wider than the whole row is broken by glyph (CSS
// `overflow-wrap: break-word`), so long URLs and revealed link markup still wrap
// completely inside a narrow column. Returns the longest prefix that fits,
// always at least one glyph so callers always advance.
size_t FitLongChunk(const std::wstring& text, size_t i, size_t end,
                    float fontSize, int weight, const std::wstring& family,
                    float maxWidth, bool italic = false) {
    float w = 0.0f;
    size_t k = i;
    while (k < end) {
        const float cw = MeasureText(text.substr(k, 1), fontSize, weight, family, italic);
        if (k > i && w + cw > maxWidth) break;
        w += cw;
        ++k;
    }
    return std::max(k, i + 1);
}

struct WrapPiece {
    bool wrap = false;  // caller advances to a new visual row and retries i
    size_t end = 0;     // end offset of the piece to consume when !wrap
    float width = 0.0f; // measured width of [i, end)
};

// Shared greedy wrap decision so the painter and layout replay agree on every
// break point. `x` is the current offset from the row's left edge; `maxWidth` is
// the full row width. A chunk that does not fit moves whole to the next row;
// only a chunk wider than an empty row is split by glyph.
WrapPiece NextWrapPiece(const std::wstring& text, size_t i, float x,
                        float fontSize, int weight,
                        const std::wstring& family, float maxWidth,
                        bool italic = false) {
    const InlineChunk chunk = NextInlineChunk(text, i);
    const size_t j = chunk.end;
    const std::wstring word = text.substr(i, j - i);
    float width = MeasureText(word, fontSize, weight, family, italic);
    const bool noStart = word.size() == 1 &&
                         std::wcschr(kNoStart, word[0]) != nullptr;
    const bool noEnd = word.size() == 1 &&
                       std::wcschr(kNoEnd, word[0]) != nullptr;

    if (noEnd && x > 0.0f && x + width <= maxWidth && j < text.size()) {
        // Kinsoku: keep an opening bracket with the word that follows it.
        const InlineChunk next = NextInlineChunk(text, j);
        const float nextW = MeasureText(text.substr(j, next.end - j),
                                        fontSize, weight, family, italic);
        if (x + width + nextW > maxWidth) return {true, j, width};
    }
    if (!noStart && x + width > maxWidth && x > 0.0f) {
        return {true, j, width};
    }
    if (x + width > maxWidth && j - i > 1) {
        const size_t cut = FitLongChunk(text, i, j, fontSize, weight, family, maxWidth, italic);
        width = MeasureText(text.substr(i, cut - i), fontSize, weight, family, italic);
        return {false, cut, width};
    }
    return {false, j, width};
}

// Draws styled segments with word/character wrapping. Returns the number of
// visual lines used and the bottom y.
float DrawSegments(wui::PaintCtx& ctx, const std::wstring& text, unsigned flags,
                   const wui::Rect& area, float& x, float& y, float lineH,
                   float fontSize, Theme theme,
                   std::vector<PreviewWidget::LinkHit>* links,
                   const std::string& dest = std::string(), unsigned extraFlags = 0) {
    if (text.empty()) return 0.0f;
    flags |= extraFlags;
    const bool dark = ThemeIsDark(theme);
    const bool revealed = (flags & jrim::kInlineRevealed) != 0;
    const bool isLink = (flags & 16) != 0;
    // A revealed link keeps its link identity (accent + underline, no code pill);
    // other raw markup and code spans get the mono pill so they read as syntax.
    const bool codeLike = ((flags & 8) != 0 || revealed) && !(revealed && isLink);
    const int weight = (!revealed && (flags & 1)) ? wui::WeightSemiBold : wui::WeightNormal;
    const bool italic = !revealed && (flags & 2) != 0;
    const std::wstring family = ((flags & 8) || revealed) ? kMono : kUi;
    const wui::Color base = codeLike ? InlineCodeColor(theme)
                                     : Token(wui::Token::TextPrimary);
    wui::Color color = base;
    if (flags & 16) color = theme == Theme::GoldPrint ? goldprint::LinkInk
                                                     : Token(wui::Token::Accent);
    if (flags & 32) color = dark ? Fixed(1.0f, 0.86f, 0.35f) : Rgb(0x8A5A2B);
    if (flags & 64) color = Token(wui::Token::Accent);
    const float right = area.x + area.w;

    // Inline formula: one atomic run typeset by MicroTeX. It never breaks
    // mid-formula; wrapping happens before it, like a very long word.
    if (flags & 128) {
        const wui::Color ink = wui::ResolveColor(color, MakeThemePalette(theme));
        float mw = 0.0f, mh = 0.0f;
        if (MeasureInlineMath(text, fontSize, ink, &mw, &mh)) {
            if (x + mw > right && x > area.x) {
                x = area.x;
                y += lineH;
            }
            PaintInlineMath(ctx, text, wui::Rect{x, y, mw, lineH}, ink, fontSize);
            x += mw;
            return 0.0f;
        }
        // Typesetting unavailable: paint the Unicode approximation as text.
        return DrawSegments(ctx, MathToDisplay(text, false), flags & ~128u, area, x, y, lineH,
                            fontSize, theme, links, dest, extraFlags);
    }

    // Units on the same visual row are coalesced into one draw call: breaking
    // between every CJK glyph is needed for accurate wrap points, but drawing
    // one glyph at a time would be slow and split phrases across paint ops.
    float batchX = x;
    float batchY = y;
    float batchW = 0.0f;
    std::wstring batchText;
    const auto flushBatch = [&]() {
        if (batchText.empty()) return;
        std::wstring painted = batchText;
        while (!painted.empty() && (painted.back() == L' ' || painted.back() == L'\t' ||
                                    painted.back() == L'\r' || painted.back() == L'\n')) {
            painted.pop_back();
        }
        const wui::Rect r{batchX, batchY, batchW, lineH};
        if (!painted.empty()) {
            // Inline code (and revealed raw markup) gets a soft capsule behind
            // the glyphs. Draw it per visual row so a wrapped code span paints
            // one pill on each row instead of one oversized box.
            if (codeLike) {
                const float pillW = MeasureText(painted, fontSize, weight, family, italic);
                const float padX = fontSize * 0.22f;
                const float padY = fontSize * 0.12f;
                ctx.FillRoundRect(
                    wui::Rect{batchX - padX, batchY + padY,
                              pillW + padX * 2.0f, lineH - padY * 2.0f},
                    fontSize * 0.20f, InlineCodePillColor(theme, revealed));
            }
            // DWrite wraps inside the draw rect, and a rect exactly as wide as
            // MeasureText reported can round down just enough to push the last
            // glyph onto a second row ("驱动方式" became "驱动方" / "式"). Give
            // the draw rect a little slack and forbid wrapping inside a run, so
            // two lines can never be crammed into one `lineH` rect.
            ctx.DrawTextSingleLine(painted, wui::Rect{batchX, batchY, batchW + 8.0f, lineH},
                                   color, fontSize, weight, wui::TextAlign::Left, family, italic);
        }
        if (flags & 4) {
            ctx.DrawLine(wui::Point{batchX, batchY + lineH * 0.5f},
                         wui::Point{batchX + batchW, batchY + lineH * 0.5f}, color, 1.0f);
        }
        if (flags & 16) {
            // Links carry a visible underline in the accent colour; without it
            // they read as ordinary tinted text and were reported as unstyled.
            const float uy = batchY + lineH * 0.84f;
            ctx.DrawLine(wui::Point{batchX, uy}, wui::Point{batchX + batchW, uy},
                         color, 1.0f);
            if (links && !dest.empty()) links->push_back({r, dest, painted});
        }
        batchText.clear();
        batchW = 0.0f;
    };

    for (size_t i = 0; i < text.size();) {
        const WrapPiece p = NextWrapPiece(text, i, x - area.x, fontSize, weight,
                                          family, right - area.x, italic);
        if (p.wrap) {
            flushBatch();
            x = area.x;
            y += lineH;
            batchX = x;
            batchY = y;
            continue;
        }
        batchText += text.substr(i, p.end - i);
        batchW += p.width;
        x += p.width;
        i = p.end;
    }
    flushBatch();
    return 0.0f;
}

float LayoutSegments(wui::PaintCtx& ctx, const std::string& text, const wui::Rect& area,
                     float& y, float lineH, float fontSize, Theme theme,
                     std::vector<PreviewWidget::LinkHit>* links = nullptr,
                     const InlineRefs* refs = nullptr, unsigned extraFlags = 0,
                     size_t revealAt = static_cast<size_t>(-1)) {
    // A block span ends with the line break that terminates it. The renderer
    // centres each run vertically inside its rect, so a trailing newline turns
    // the last word into a two-line layout and lifts it half a line above the
    // rest of the row (Latin words keep the newline, CJK ones do not).
    size_t end = text.size();
    while (end > 0 && (text[end - 1] == '\r' || text[end - 1] == '\n')) --end;
    const std::string body = end == text.size() ? text : text.substr(0, end);
    float x = area.x;
    const float startY = y;
    for (const auto& seg : ParseInline(body, refs, revealAt)) {
        DrawSegments(ctx, seg.text, seg.flags, area, x, y, lineH, fontSize, theme,
                     links, seg.dest, extraFlags);
    }
    if (x > area.x) y += lineH;
    return y - startY;
}

} // namespace

// Numeric labels keep their own number (so [^2] prints as 2 even when its
// definition sits above [^1]); other labels take the next free slot. The
// definitions are then sorted by number for the end-of-document list.
// Scanning is incremental: the parser appends blocks over many frames, and a
// 100 MB document ends with ~700k of them, so a full rescan per paint made
// every scroll frame take ~100 ms. New blocks are folded in as they arrive;
// an edit (which bumps doc.revision) drops the cache and rescans once.
void PreviewWidget::EnsureFootnoteCache() const {
    const Doc& doc = state_->doc;
    if (footnoteRevision_ != doc.revision || footnoteScanned_ > doc.blocks.size()) {
        footnoteRevision_ = doc.revision;
        footnoteScanned_ = 0;
        footnoteDirty_ = false;
        footnoteDefs_.clear();
        footnoteLabels_.clear();
        footnoteNumbers_.clear();
        footnoteEntries_.clear();
    }
    if (footnoteScanned_ == doc.blocks.size() && !footnoteDirty_) return;

    const TextBuffer& buffer = state_->buffer;
    const size_t bufferSize = buffer.Size();
    std::vector<std::string> found;
    for (size_t i = footnoteScanned_; i < doc.blocks.size(); ++i) {
        const Block& block = doc.blocks[i];
        if (block.kind == BlockKind::Footnote) {
            footnoteDefs_.push_back({i, block.label});
            footnoteLabels_.push_back(block.label);
            footnoteDirty_ = true;
        } else if (block.kind != BlockKind::Code && block.kind != BlockKind::Math &&
                   block.kind != BlockKind::LinkDef) {
            const size_t start = std::min(block.contentStart, bufferSize);
            const size_t end = std::min(block.end, bufferSize);
            if (end > start) {
                found.clear();
                CollectFootnoteRefs(buffer.Slice(start, end - start), found);
                if (!found.empty()) {
                    for (std::string& label : found) footnoteLabels_.push_back(std::move(label));
                    footnoteDirty_ = true;
                }
            }
        }
    }
    footnoteScanned_ = doc.blocks.size();
    if (!footnoteDirty_) return;

    footnoteNumbers_.clear();
    std::unordered_set<size_t> used;
    for (const std::string& label : footnoteLabels_) {
        if (label.empty() || footnoteNumbers_.count(label)) continue;
        size_t value = 0;
        if (PositiveNumber(label, value) && !used.count(value)) {
            footnoteNumbers_[label] = value;
            used.insert(value);
        }
    }
    size_t next = 1;
    for (const std::string& label : footnoteLabels_) {
        if (label.empty() || footnoteNumbers_.count(label)) continue;
        while (used.count(next)) ++next;
        footnoteNumbers_[label] = next;
        used.insert(next);
    }
    footnoteEntries_.clear();
    footnoteEntries_.reserve(footnoteDefs_.size());
    for (const FootnoteDef& def : footnoteDefs_) {
        const auto it = footnoteNumbers_.find(def.label);
        footnoteEntries_.push_back({def.block, it == footnoteNumbers_.end() ? 0 : it->second});
    }
    std::stable_sort(footnoteEntries_.begin(), footnoteEntries_.end(),
                     [](const FootnoteEntry& a, const FootnoteEntry& b) {
                         return a.number < b.number;
                     });
    footnoteDirty_ = false;
}

// ===========================================================================
// TitleBarWidget
// ===========================================================================
TitleBarWidget::TitleBarWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

int TitleBarWidget::Hit(float x, float y) const {
    const wui::Rect b = Bounds();
    x -= b.x;
    y -= b.y;
    if (y < 0 || y > b.h) return 0;
    const float w = b.w;
    if (x >= w - kWindowButtonsSpan && x < w) {
        if (x < w - kWinButtonW * 2.0f) return 1;
        if (x < w - kWinButtonW) return 2;
        return 3;
    }
    const float bx = ModeButtonX(w);
    if (x >= bx && x < bx + kModeButtonW) return 21;
    return 0;
}

bool TitleBarWidget::IsInteractive(float x, float y) const {
    const wui::Rect b = Bounds();
    if (y < b.y || y > b.Bottom()) return false;
    if (x >= b.x + b.w - kWindowButtonsSpan) return true;
    return Hit(x, y) != 0;
}

void TitleBarWidget::OnPointerDown(const wui::Point& p) { pressed_ = Hit(p.x, p.y); }

void TitleBarWidget::OnPointerUp(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (pressed_ && pressed_ == hit) {
        if (pressed_ <= 3 && onWindowButton_) {
            onWindowButton_(pressed_ - 2); // 1 -> -1 (min), 2 -> 0 (max), 3 -> 1 (close)
        } else if (pressed_ == 21 && onModeButton_) {
            onModeButton_();
        }
    }
    pressed_ = 0;
}

void TitleBarWidget::OnPointerMove(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (hit != hover_) { hover_ = hit; Invalidate(wui::AffectsRender); }
}

void TitleBarWidget::OnPointerLeave() {
    wui::Widget::OnPointerLeave();
    // Leaving the strip (into the document, tabs or another control) must drop
    // the button highlight; otherwise the last hovered glyph stays lit.
    if (hover_ != 0) { hover_ = 0; Invalidate(wui::AffectsRender); }
}

void TitleBarWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::CardBackground));
    ctx.DrawLine(wui::Point{b.x, b.Bottom() - 1}, wui::Point{b.Right(), b.Bottom() - 1},
                 Token(wui::Token::CardBorder), 1.0f);

    const float w = b.w;
    const wui::Rect r{b.x + ModeButtonX(w), b.y + 7, kModeButtonW, b.h - 14};
    const bool hot = hover_ == 21 || pressed_ == 21;
    const bool active = state_->mode == Mode::Split;
    if (active) {
        ctx.FillRoundRect(r, 6.0f, Token(hot ? wui::Token::ControlFillHover
                                             : wui::Token::ControlFill));
    } else if (hot) {
        ctx.FillRoundRect(r, 6.0f, Token(wui::Token::ControlFill));
    }
    const wui::Color ink = active ? Token(wui::Token::TextPrimary)
                                  : Token(wui::Token::TextSecondary);
    const float ix = r.x + (r.w - 14.0f) * 0.5f;
    const float iy = r.y + (r.h - 12.0f) * 0.5f;
    ctx.StrokeRect(wui::Rect{ix, iy, 14, 12}, ink, 1.2f, 1.5f);
    ctx.DrawLine(wui::Point{ix + 7, iy + 1}, wui::Point{ix + 7, iy + 11}, ink, 1.2f);

    // Draw window glyphs as geometry: text glyphs have different optical sizes.
    auto winButton = [&](int id, float x, bool danger = false) {
        const bool hot = hover_ == id || pressed_ == id;
        const wui::Rect r{b.x + x, b.y, kWinButtonW, b.h};
        if (hot) {
            ctx.FillRect(r, danger ? Fixed(0.85f, 0.25f, 0.27f)
                                   : Token(wui::Token::ControlFillHover));
        }
        // The close button turns red on hover, so its glyph flips to white to
        // stay readable over the danger fill.
        const wui::Color glyph = (danger && hot) ? Fixed(1.0f, 1.0f, 1.0f)
                                                 : Token(wui::Token::TextPrimary);
        const float cx = r.x + r.w * 0.5f;
        const float cy = r.y + r.h * 0.5f;
        if (id == 1) {
            ctx.DrawLine(wui::Point{cx - 6, cy}, wui::Point{cx + 6, cy}, glyph, 1.4f);
        } else if (id == 2) {
            ctx.StrokeRect(wui::Rect{cx - 6, cy - 6, 12, 12}, glyph, 1.4f, 1.0f);
        } else {
            ctx.DrawLine(wui::Point{cx - 5.5f, cy - 5.5f},
                         wui::Point{cx + 5.5f, cy + 5.5f}, glyph, 1.4f);
            ctx.DrawLine(wui::Point{cx + 5.5f, cy - 5.5f},
                         wui::Point{cx - 5.5f, cy + 5.5f}, glyph, 1.4f);
        }
    };
    winButton(1, w - kWindowButtonsSpan);
    winButton(2, w - kWinButtonW * 2.0f);
    winButton(3, w - kWinButtonW, true);
}

// ===========================================================================
// ToolBarWidget
// ===========================================================================
ToolBarWidget::ToolBarWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

std::vector<ToolBarWidget::Button> ToolBarWidget::Buttons() const {
    return {
        {8, 56, L"新建", Command::New},
        {68, 56, L"打开", Command::Open},
        {128, 56, L"保存", Command::Save},
        {196, 56, L"源码", Command::ModeSource},
        {256, 56, L"分栏", Command::ModeSplit},
        {316, 56, L"预览", Command::ModePreview},
        {390, 56, ThemeShortName(state_->theme), Command::Theme},
        {460, 56, L"帮助", Command::Help},
    };
}

int ToolBarWidget::Hit(float x, float y) const {
    if (y < 0 || y > Bounds().h) return -1;
    const auto buttons = Buttons();
    for (size_t i = 0; i < buttons.size(); ++i) {
        if (x >= buttons[i].x && x < buttons[i].x + buttons[i].w) return static_cast<int>(i);
    }
    return -1;
}

void ToolBarWidget::OnPointerDown(const wui::Point& p) {
    pressed_ = Hit(p.x, p.y);
    if (pressed_ < 0) return;
    const auto buttons = Buttons();
    const Command cmd = buttons[static_cast<size_t>(pressed_)].command;
    if (state_->OnCommand) state_->OnCommand(cmd);
}

void ToolBarWidget::OnPointerUp(const wui::Point& p) { (void)p; pressed_ = -1; }

void ToolBarWidget::OnPointerMove(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (hit != hover_) { hover_ = hit; Invalidate(wui::AffectsRender); }
}

void ToolBarWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::CardBackground));
    ctx.DrawLine(wui::Point{b.x, b.Bottom() - 1}, wui::Point{b.Right(), b.Bottom() - 1},
                 Token(wui::Token::CardBorder), 1.0f);
    const auto buttons = Buttons();
    for (size_t i = 0; i < buttons.size(); ++i) {
        const auto& btn = buttons[i];
        const wui::Rect r{b.x + btn.x, b.y + 5, btn.w, b.h - 10};
        const bool active = static_cast<int>(i) == hover_ || static_cast<int>(i) == pressed_;
        if (active) ctx.FillRoundRect(r, 5.0f, Token(wui::Token::ControlFillHover));
        const Mode mode = state_->mode;
        const bool selected = (btn.command == Command::ModeSource && mode == Mode::Source) ||
                              (btn.command == Command::ModeSplit && mode == Mode::Split) ||
                              (btn.command == Command::ModePreview && mode == Mode::Preview);
        if (selected) ctx.StrokeRect(r, Token(wui::Token::Accent), 1.5f, 5.0f);
        ctx.DrawText(btn.label, r, selected ? Token(wui::Token::Accent)
                                            : Token(wui::Token::TextPrimary),
                     12.5f, wui::WeightNormal, wui::TextAlign::Center, kUi);
    }
    ctx.DrawLine(wui::Point{b.x + 186, b.y + 9}, wui::Point{b.x + 186, b.Bottom() - 9},
                 Token(wui::Token::CardBorder), 1.0f);
    ctx.DrawLine(wui::Point{b.x + 380, b.y + 9}, wui::Point{b.x + 380, b.Bottom() - 9},
                 Token(wui::Token::CardBorder), 1.0f);
}

// ===========================================================================
// SourceEditorWidget
// ===========================================================================
SourceEditorWidget::SourceEditorWidget(std::shared_ptr<AppState> state)
    : state_(std::move(state)) {}

float SourceEditorWidget::WrapWidth() const {
    // No line-number gutter: 8px left/right padding plus the scrollbar.
    return std::max(8.0f, Bounds().w - 8.0f - kScrollbarW - 8.0f);
}

float SourceEditorWidget::SourceCharWidth(wchar_t ch) const {
    const auto found = glyphWidths_.find(ch);
    if (found != glyphWidths_.end()) return found->second;
    // DirectWrite trims trailing whitespace from layout metrics, so measuring a
    // lone space returns 0. Probe with a trailing 'a' to keep the advance.
    const float size = S(kMonoSize);
    const float tail = MeasureText(L"a", size, wui::WeightNormal, kMono);
    const float w = MeasureText(std::wstring(1, ch) + L"a", size, wui::WeightNormal,
                                kMono) - tail;
    const float advance = w > 0.0f ? w : 0.0f;
    // A long CJK/emoji document can touch thousands of code points; the cache is
    // a speed-up, not state, so it is dropped wholesale rather than grown forever.
    if (glyphWidths_.size() >= kMaxGlyphWidths) glyphWidths_.clear();
    glyphWidths_[ch] = advance;
    return advance;
}

void SourceEditorWidget::EnsureWrapLayout() const {
    const float width = WrapWidth();
    const auto revision = static_cast<unsigned long long>(state_->doc.revision);
    const size_t bufferSize = state_->buffer.Size();
    const size_t lineCount = state_->buffer.LineCount();
    if (!wrapRows_.empty() && wrapWidth_ == width && wrapRevision_ == revision &&
        wrapBufferSize_ == bufferSize && wrapLineCount_ == lineCount &&
        wrapFontScale_ == state_->fontScale) {
        return;
    }
    if (wrapFontScale_ != state_->fontScale) {
        glyphWidths_.clear();
        wrapFontScale_ = state_->fontScale;
    }

    wrapRows_.clear();
    wrapRows_.reserve(lineCount);
    if (bufferSize > kLargeDocWrapBytes || lineCount > kLargeDocWrapLines) {
        // One LineStart per line is enough: the previous line ends just before
        // the next one starts. This avoids both the per-glyph measurement and a
        // second binary search per line through the chunk index.
        size_t base = state_->buffer.LineStart(0);
        for (size_t line = 0; line < lineCount; ++line) {
            const size_t next = line + 1 < lineCount
                ? state_->buffer.LineStart(line + 1) : bufferSize;
            wrapRows_.push_back({line, base, next > base ? next - 1 : base});
            base = next;
        }
        wrapWidth_ = width;
        wrapRevision_ = revision;
        wrapBufferSize_ = bufferSize;
        wrapLineCount_ = lineCount;
        return;
    }
    const float limit = std::max(1.0f, width);
    struct Cell {
        size_t byte = 0;
        float width = 0.0f;
        bool breakable = false;
        wchar_t ch = 0;
    };
    // Punctuation that must not start a wrapped row.
    const auto closingPunct = [](wchar_t c) {
        switch (c) {
            case L',': case L'.': case L';': case L':': case L'!': case L'?':
            case L')': case L']': case L'}':
            case 0x3001: case 0x3002: case 0xFF0C: case 0xFF1B: case 0xFF1A:
            case 0xFF01: case 0xFF1F: case 0xFF09: case 0x300B: case 0x300D:
            case 0x300F: case 0x3011: case 0xFF3D:
                return true;
            default:
                return false;
        }
    };
    for (size_t line = 0; line < lineCount; ++line) {
        const std::string text = state_->buffer.Line(line);
        const size_t base = state_->buffer.LineStart(line);
        std::vector<Cell> cells;
        cells.reserve(text.size());
        size_t i = 0;
        wchar_t ch = 0;
        while (i < text.size()) {
            const size_t start = i;
            if (!NextUtf8(text, i, ch)) break;
            // CJK has no spaces, so a row may also break between two wide
            // glyphs; otherwise a Chinese paragraph is one long "word" and
            // list markers end up alone on their own row.
            const bool wide = ch > 0x2E80;
            cells.push_back({start, SourceCharWidth(ch),
                             std::iswspace(static_cast<wint_t>(ch)) != 0 || wide, ch});
        }
        if (cells.empty()) {
            wrapRows_.push_back({line, base, base});
            continue;
        }

        size_t start = 0;
        while (start < cells.size()) {
            float x = 0.0f;
            size_t end = start;
            size_t breakAt = start;
            while (end < cells.size()) {
                const Cell& cell = cells[end];
                if (x + cell.width > limit && end > start) break;
                if (cell.breakable &&
                    (end + 1 >= cells.size() || !closingPunct(cells[end + 1].ch))) {
                    breakAt = end + 1;
                }
                x += cell.width;
                ++end;
            }
            // Only honour a whitespace break when the row actually overflowed;
            // otherwise the whole remaining line fits and stopping at its last
            // space would split short lines (e.g. "- item") into two rows.
            const size_t stop = (end < cells.size() && breakAt > start && breakAt <= end)
                ? breakAt : end;
            // Both ends of a row are absolute buffer offsets; cells carry
            // line-relative bytes, so the line base has to be added to each.
            const size_t rowBegin = base + cells[start].byte;
            const size_t rowEnd = stop < cells.size()
                ? base + cells[stop].byte
                : base + text.size();
            wrapRows_.push_back({line, rowBegin, rowEnd});
            start = stop;
        }
    }
    wrapWidth_ = width;
    wrapRevision_ = revision;
    wrapBufferSize_ = bufferSize;
    wrapLineCount_ = lineCount;
}

size_t SourceEditorWidget::VisualRowCount() const {
    EnsureWrapLayout();
    return std::max<size_t>(1, wrapRows_.size());
}

size_t SourceEditorWidget::RowAt(float y) const {
    EnsureWrapLayout();
    const size_t count = VisualRowCount();
    const float local = y - Bounds().y + state_->sourceScroll;
    if (local <= 0.0f) return 0;
    return std::min<size_t>(static_cast<size_t>(local / LineH()), count - 1);
}

float SourceEditorWidget::RowY(size_t row) const {
    return Bounds().y + static_cast<float>(row) * LineH() - state_->sourceScroll;
}

size_t SourceEditorWidget::RowOfOffset(size_t offset) const {
    EnsureWrapLayout();
    if (wrapRows_.empty()) return 0;
    const auto it = std::upper_bound(
        wrapRows_.begin(), wrapRows_.end(), offset,
        [](size_t value, const WrapRow& row) { return value < row.begin; });
    size_t index = it == wrapRows_.begin()
        ? 0 : static_cast<size_t>(it - wrapRows_.begin() - 1);
    // A soft-wrapped row starts exactly where the previous row ends. The caret
    // belongs to the continuation there; otherwise it is painted at the right
    // edge of the row above.
    while (index + 1 < wrapRows_.size() &&
           wrapRows_[index + 1].begin == offset &&
           wrapRows_[index + 1].line == wrapRows_[index].line) {
        ++index;
    }
    return index;
}

std::pair<size_t, float> SourceEditorWidget::CharAtRow(
    size_t row, float x, const wui::ThemePalette& palette) const {
    (void)palette;
    EnsureWrapLayout();
    const float left = Bounds().x + 8.0f;
    if (wrapRows_.empty()) return {state_->buffer.Size(), left};
    const WrapRow& wrapped = wrapRows_[std::min(row, wrapRows_.size() - 1)];
    const std::string bytes = state_->buffer.Slice(
        wrapped.begin, wrapped.end > wrapped.begin ? wrapped.end - wrapped.begin : 0);
    float cx = left;
    size_t off = wrapped.begin;
    size_t i = 0;
    wchar_t ch = 0;
    while (NextUtf8(bytes, i, ch)) {
        const float w = SourceCharWidth(ch);
        if (x < cx + w * 0.5f) return {off, cx};
        cx += w;
        off = wrapped.begin + i;
    }
    return {wrapped.end, cx};
}

size_t SourceEditorWidget::CaretRow() const {
    EnsureWrapLayout();
    if (wrapRows_.empty()) {
        caretRow_ = 0;
        return 0;
    }
    const auto revision = static_cast<unsigned long long>(state_->doc.revision);
    const size_t bufferSize = state_->buffer.Size();
    // The cached row also carries the intent of the last click or caret move,
    // which resolves the ambiguity at soft-wrap boundaries where two rows share
    // the caret offset. It is only reused while the buffer is unchanged.
    if (caretRowRevision_ == revision && caretRowBufferSize_ == bufferSize &&
        caretRow_ < wrapRows_.size() &&
        state_->caret >= wrapRows_[caretRow_].begin &&
        state_->caret <= wrapRows_[caretRow_].end) {
        return caretRow_;
    }
    caretRow_ = RowOfOffset(state_->caret);
    caretRowRevision_ = revision;
    caretRowBufferSize_ = bufferSize;
    return caretRow_;
}

float SourceEditorWidget::CaretX(size_t offset, const wui::ThemePalette& palette) const {
    (void)palette;
    EnsureWrapLayout();
    const float left = Bounds().x + 8.0f;
    if (wrapRows_.empty()) return left;
    const size_t row = offset == state_->caret ? CaretRow() : RowOfOffset(offset);
    const WrapRow& wrapped = wrapRows_[row];
    const size_t end = std::min(offset, wrapped.end);
    const size_t from = std::min(wrapped.begin, end);
    const std::string bytes = state_->buffer.Slice(from, end - from);
    float x = left;
    size_t i = 0;
    wchar_t ch = 0;
    while (NextUtf8(bytes, i, ch)) x += SourceCharWidth(ch);
    return x;
}

void SourceEditorWidget::MoveCaretTo(size_t offset, bool extend, size_t row) {
    if (extend && state_->selAnchor == static_cast<size_t>(-1)) {
        state_->selAnchor = state_->caret;
    } else if (!extend) {
        state_->selAnchor = static_cast<size_t>(-1);
    }
    state_->caret = std::min(offset, state_->buffer.Size());
    state_->caretColumn = -1;
    if (row == static_cast<size_t>(-1)) {
        caretRow_ = RowOfOffset(state_->caret);
    } else {
        caretRow_ = std::min(row, VisualRowCount() - 1);
    }
    caretRowRevision_ = static_cast<unsigned long long>(state_->doc.revision);
    caretRowBufferSize_ = state_->buffer.Size();
}

void SourceEditorWidget::SelectAll() {
    state_->selAnchor = 0;
    state_->caret = state_->buffer.Size();
    state_->caretColumn = -1;
    caretRowRevision_ = ~0ULL;
}

void SourceEditorWidget::InsertText(const std::string& utf8) {
    size_t from = state_->caret, to = state_->caret;
    if (state_->selAnchor != static_cast<size_t>(-1)) {
        from = std::min(from, state_->selAnchor);
        to = std::max(to, state_->selAnchor);
    }
    state_->EditAt(from, to - from, utf8);
    // EditAt resets the column to 0, which would make the next Up/Down jump to
    // the start of the neighbouring row instead of keeping the column.
    state_->caretColumn = -1;
    caretRowRevision_ = ~0ULL;
}

float SourceEditorWidget::ContentHeight() const {
    return static_cast<float>(VisualRowCount()) * LineH();
}

void SourceEditorWidget::ApplyScroll(float value) {
    const float max = std::max(0.0f, ContentHeight() - Bounds().h);
    state_->sourceScroll = std::clamp(value, 0.0f, max);
    if (state_->mode == Mode::Split && state_->scrollSync) {
        // Anchor the preview by line, not by ratio: a 100 MB document keeps its
        // preview height growing while it streams in, so a ratio mapping slides
        // forever instead of landing on the matching spot.
        EnsureWrapLayout();
        if (!wrapRows_.empty()) {
            const size_t row = std::min<size_t>(
                static_cast<size_t>(state_->sourceScroll / LineH()),
                wrapRows_.size() - 1);
            const float within =
                state_->sourceScroll - static_cast<float>(row) * LineH();
            const float target =
                state_->rows.Prefix(wrapRows_[row].line) + PreviewTopPad() - within;
            const float previewMax = std::max(0.0f,
                state_->rows.Total() + PreviewTopPad() - Bounds().h);
            state_->previewScroll = std::clamp(target, 0.0f, previewMax);
        }
    }
}

void SourceEditorWidget::RevealCaret() {
    const size_t row = CaretRow();
    const float y = static_cast<float>(row) * LineH();
    const float top = state_->sourceScroll;
    const float bottom = top + Bounds().h;
    const float margin = LineH() * 2.0f;
    if (y < top + margin) {
        ApplyScroll(y - margin);
    } else if (y + LineH() > bottom - margin) {
        ApplyScroll(y + LineH() - Bounds().h + margin);
    }
    Invalidate(wui::AffectsRender);
}

void SourceEditorWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    const wui::Rect b = Bounds();
    const float maxScroll = std::max(0.0f, ContentHeight() - b.h);
    if (state_->sourceScroll > maxScroll) ApplyScroll(state_->sourceScroll);
    ctx.FillRect(b, Token(wui::Token::AppBackground));
    // The line-number gutter shares the editor background so the document does
    // not get a white strip down its left edge.
    ctx.PushClip(wui::Rect{b.x, b.y, b.w - kScrollbarW, b.h});
    const size_t first = RowAt(b.y);
    const size_t last = std::min<size_t>(RowAt(b.Bottom()) + 1, VisualRowCount());
    const size_t caretRow = CaretRow();

    const size_t selA = state_->selAnchor;
    const size_t selB = state_->caret;
    const size_t selFrom = selA == static_cast<size_t>(-1) ? 0 : std::min(selA, selB);
    const size_t selTo = selA == static_cast<size_t>(-1) ? 0 : std::max(selA, selB);

    // Search results and bookmarked marks are painted as strong bands behind
    // the glyphs of the visible rows. Only ranges intersecting the viewport
    // are collected, then each character looks them up in O(log n).
    struct HiRange {
        size_t begin;
        size_t end;
    };
    std::vector<HiRange> visibleMatches;
    std::vector<HiRange> visibleMarks;
    size_t activeBegin = 0;
    size_t activeEnd = 0;
    const bool hasActiveMatch = ActiveMatchRange(*state_, activeBegin, activeEnd);
    // Search hits follow the find bar's visibility; bookmarked marks are
    // persistent annotations and stay highlighted after the bar is closed.
    const bool showMatches = state_->findOpen;
    const bool showMarks = !state_->findMarks.empty();
    const bool anyHighlight = showMatches || showMarks;
    if (anyHighlight && !wrapRows_.empty() && first < wrapRows_.size() && last > first) {
        const size_t viewBegin = state_->buffer.LineStart(wrapRows_[first].line);
        const size_t lastRow = std::min(last, wrapRows_.size()) - 1;
        const size_t viewEnd = state_->buffer.LineEnd(wrapRows_[lastRow].line);
        const auto collect = [&](const std::vector<std::pair<size_t, size_t>>& src,
                                 std::vector<HiRange>& dst) {
            for (const auto& m : src) {
                const size_t b = m.first;
                const size_t e = m.first + m.second;
                if (e <= viewBegin || b >= viewEnd) continue;
                dst.push_back({b, e});
            }
            std::sort(dst.begin(), dst.end(), [](const HiRange& l, const HiRange& r) {
                return l.begin < r.begin || (l.begin == r.begin && l.end < r.end);
            });
        };
        if (showMatches) collect(state_->findMatches, visibleMatches);
        if (showMarks) collect(state_->findMarks, visibleMarks);
    }
    const SearchPalette searchColors = MakeSearchPalette(state_->theme);
    const auto inHighlights = [](const std::vector<HiRange>& ranges, size_t abs) {
        if (ranges.empty()) return false;
        auto it = std::upper_bound(ranges.begin(), ranges.end(), abs,
            [](size_t value, const HiRange& h) { return value < h.begin; });
        if (it == ranges.begin()) return false;
        --it;
        return abs < it->end;
    };
    const auto highlightKindAt = [&](size_t abs) -> int {
        if (!anyHighlight) return 0;
        if (showMatches && hasActiveMatch && abs >= activeBegin && abs < activeEnd) return 3;
        if (inHighlights(visibleMarks, abs)) return 2;
        if (showMatches && inHighlights(visibleMatches, abs)) return 1;
        return 0;
    };
    const auto highlightColor = [&](int kind) -> wui::Color {
        if (kind == 3) return searchColors.current;
        if (kind == 2) return searchColors.mark;
        return searchColors.match;
    };

    size_t decodedLine = static_cast<size_t>(-1);
    std::string bytes;
    size_t base = 0;
    std::wstring wide;
    std::vector<size_t> byteAt;
    std::vector<Tok> tokens;
    auto wideAtByte = [&](size_t absByte) {
        const size_t rel = absByte > base ? absByte - base : 0;
        const auto it = std::lower_bound(byteAt.begin(), byteAt.end(), rel);
        return static_cast<size_t>(it - byteAt.begin());
    };

    for (size_t r = first; r < last; ++r) {
        const WrapRow& wrapped = wrapRows_[r];
        const size_t line = wrapped.line;
        const float y = RowY(r);
        if (y > b.Bottom() || y + LineH() < b.y) continue;

        if (r == 0 || wrapRows_[r - 1].line != line) {
            // Line numbers retired with the gutter.
        }

        if (line != decodedLine) {
            decodedLine = line;
            bytes = state_->buffer.Line(line);
            base = state_->buffer.LineStart(line);
            wide.clear();
            byteAt.clear();
            size_t i = 0;
            wchar_t ch = 0;
            while (NextUtf8(bytes, i, ch)) {
                const size_t width = ch < 0x80 ? 1 : (ch < 0x800 ? 2 : (ch < 0x10000 ? 3 : 4));
                byteAt.push_back(i - width);
                wide.push_back(ch);
            }
            byteAt.push_back(bytes.size());
            const Block* blk = state_->doc.BlockForLine(line);
            Lang lang = Lang::None;
            if (blk && blk->kind == BlockKind::Code) lang = LangFromString(blk->language);
            bool inComment = false;
            tokens = HighlightLine(wide, lang, inComment);
        }

        const size_t rowBegin = wideAtByte(wrapped.begin);
        const size_t rowEnd = wideAtByte(wrapped.end);

        // An active IME composition is previewed inline at the caret, so the
        // glyphs from the caret onwards have to move right by its width;
        // otherwise the pinyin letters overlap the text that follows them.
        const bool composingHere = !composition_.empty() && r == caretRow &&
            state_->caret >= wrapped.begin && state_->caret <= wrapped.end;
        float compW = 0.0f;
        size_t compAt = rowEnd;
        if (composingHere) {
            for (wchar_t c : composition_) compW += SourceCharWidth(c);
            compAt = std::min(wideAtByte(state_->caret), rowEnd);
        }

        float x = b.x + 8.0f;
        // Draws one contiguous run of the row at an explicit x offset.
        auto paintRun = [&](size_t a, size_t z, float x0, TokKind kind) {
            if (z <= a || a >= wide.size()) return;
            const std::wstring text = wide.substr(a, z - a);
            float w = 0.0f;
            for (size_t k = a; k < z; ++k) w += SourceCharWidth(wide[k]);
            if (selA != static_cast<size_t>(-1) || anyHighlight) {
                float cx = x0;
                size_t w2 = a;
                while (w2 < z) {
                    const size_t abs = base + byteAt[w2];
                    const int hlKind = highlightKindAt(abs);
                    const float cw = SourceCharWidth(wide[w2]);
                    if (hlKind != 0) {
                        float spanW = cw;
                        size_t next = w2 + 1;
                        while (next < z) {
                            if (highlightKindAt(base + byteAt[next]) != hlKind) break;
                            spanW += SourceCharWidth(wide[next]);
                            ++next;
                        }
                        ctx.FillRect(wui::Rect{cx, y, spanW, LineH()},
                                     highlightColor(hlKind));
                        cx += spanW;
                        w2 = next;
                        continue;
                    }
                    if (abs >= selFrom && abs < selTo) {
                        ctx.FillRect(wui::Rect{cx, y, cw, LineH()},
                                     Token(wui::Token::Selection));
                    }
                    cx += cw;
                    ++w2;
                }
            }
            // DirectWrite trims trailing whitespace from layout metrics, so the
            // advance comes from the per-glyph widths the caret also uses; the
            // box is only padded so the last glyph is not clipped.
            ctx.DrawText(text, wui::Rect{x0, y, w + 4.0f, LineH()},
                         SyntaxColor(kind, state_->theme), S(kMonoSize), wui::WeightNormal,
                         wui::TextAlign::Left, kMono);
        };
        auto drawSpan = [&](size_t a, size_t z, TokKind kind) {
            a = std::max(a, rowBegin);
            z = std::min(z, rowEnd);
            if (z <= a || a >= wide.size()) return;
            z = std::min(z, wide.size());
            float w = 0.0f;
            for (size_t k = a; k < z; ++k) w += SourceCharWidth(wide[k]);
            // x stays the unshifted end of the text drawn so far; the preview
            // offset is only added to the draw position, otherwise it would be
            // accumulated once per span.
            const bool after = compW > 0.0f && compAt <= a;
            if (compW > 0.0f && !after && compAt < z) {
                // Split at the caret so only the tail is pushed aside; the tail
                // starts after the head part, then skips the preview width.
                float headW = 0.0f;
                for (size_t k = a; k < compAt; ++k) headW += SourceCharWidth(wide[k]);
                paintRun(a, compAt, x, kind);
                paintRun(compAt, z, x + headW + compW, kind);
            } else {
                paintRun(a, z, x + (after ? compW : 0.0f), kind);
            }
            x += w;
        };
        size_t cursor = 0;
        for (const auto& t : tokens) {
            drawSpan(cursor, t.start, TokKind::Plain);
            drawSpan(t.start, t.start + t.len, t.kind);
            cursor = t.start + t.len;
        }
        drawSpan(cursor, wide.size(), TokKind::Plain);

        if (r == caretRow && state_->caret >= wrapped.begin &&
            state_->caret <= wrapped.end) {
            float cx = CaretX(state_->caret, palette);
            if (composingHere && compW > 0.0f) {
                // Single-line with slack so the preview never wraps at a
                // punctuation break opportunity inside the composition.
                ctx.DrawTextSingleLine(composition_, wui::Rect{cx, y, compW + 4.0f, LineH()},
                                       Token(wui::Token::TextPrimary), S(kMonoSize),
                                       wui::WeightNormal, wui::TextAlign::Left, kMono);
                ctx.DrawLine(wui::Point{cx, y + LineH() - 2.0f},
                             wui::Point{cx + compW, y + LineH() - 2.0f},
                             Token(wui::Token::Accent), 1.0f);
                cx += compW;
            }
            ctx.FillRect(wui::Rect{cx, y, 1.6f, LineH()},
                         Token(wui::Token::TextPrimary));
        }
    }
    ctx.PopClip();
    PaintScrollbar(ctx, b, state_->sourceScroll, ContentHeight(), scrolling_);
}

void SourceEditorWidget::OnContextMenu(const wui::Point& p) {
    // Right-click insert commands act at the caret; park it where the menu was
    // opened so "插入表格 / 链接 / 图片" lands in the line the user pointed at.
    if (!InScrollbar(Bounds(), p, ContentHeight())) {
        const size_t row = RowAt(p.y);
        const auto [off, x] = CharAtRow(row, p.x, wui::ThemePalette{});
        (void)x;
        MoveCaretTo(off, false, row);
        Invalidate(wui::AffectsRender);
    }
    if (OnContextMenuRequest) OnContextMenuRequest(p);
}

void SourceEditorWidget::OnPointerDown(const wui::Point& p) {
    state_->tableSelActive = false;
    state_->tableTextSel = false;
    if (InScrollbar(Bounds(), p, ContentHeight())) {
        const ScrollGeom g = ScrollGeomFor(Bounds(), state_->sourceScroll, ContentHeight());
        if (g.thumb.Contains(p)) {
            scrolling_ = true;
            dragStartY_ = p.y;
            dragStartScroll_ = state_->sourceScroll;
        } else {
            const float page = Bounds().h * 0.85f;
            ApplyScroll(state_->sourceScroll + (p.y < g.thumb.y ? -page : page));
            Invalidate(wui::AffectsRender);
        }
        return;
    }
    const size_t row = RowAt(p.y);
    const auto [off, x] = CharAtRow(row, p.x, wui::ThemePalette{});
    (void)x;
    MoveCaretTo(off, false, row);
    selecting_ = true;
    Invalidate(wui::AffectsRender);
}

void SourceEditorWidget::OnPointerMove(const wui::Point& p) {
    if (scrolling_) {
        const ScrollGeom g = ScrollGeomFor(Bounds(), dragStartScroll_, ContentHeight());
        const float travel = std::max(1.0f, Bounds().h - g.thumb.h);
        ApplyScroll(dragStartScroll_ + (p.y - dragStartY_) * g.max / travel);
        Invalidate(wui::AffectsRender);
        return;
    }
    if (!selecting_) return;
    const size_t row = RowAt(p.y);
    const auto [off, x] = CharAtRow(row, p.x, wui::ThemePalette{});
    (void)x;
    const size_t before = state_->caret;
    const size_t beforeRow = caretRow_;
    MoveCaretTo(off, true, row);
    if (state_->caret != before || caretRow_ != beforeRow) Invalidate(wui::AffectsRender);
}

void SourceEditorWidget::OnPointerUp(const wui::Point& p) {
    (void)p;
    selecting_ = false;
    if (scrolling_) { scrolling_ = false; Invalidate(wui::AffectsRender); }
}

bool SourceEditorWidget::OnPointerWheel(float deltaLines) {
    ApplyScroll(state_->sourceScroll - deltaLines * 21.0f);
    Invalidate(wui::AffectsRender);
    return true;
}

bool SourceEditorWidget::OnKeyDown(int vk, int modifiers) {
    const bool ctrl = (modifiers & wui::ModCtrl) != 0;
    const bool shift = (modifiers & wui::ModShift) != 0;
    const bool plainCtrl = ctrl && (modifiers & (wui::ModShift | wui::ModAlt)) == 0;
    const auto listEdit = [&](bool ok) {
        if (!ok) return false;
        state_->caretColumn = -1;
        caretRowRevision_ = ~0ULL;
        RevealCaret();
        return true;
    };
    const size_t caret = state_->caret;
    const wui::ThemePalette palette{};
    const float textLeft = Bounds().x + 8.0f;

    if (ctrl) {
        if (vk == 'A') { SelectAll(); return true; }
        if (vk == 'Z') {
            state_->Undo();
            state_->caretColumn = -1;
            caretRowRevision_ = ~0ULL;
            return true;
        }
        if (vk == 'Y') {
            state_->Redo();
            state_->caretColumn = -1;
            caretRowRevision_ = ~0ULL;
            return true;
        }
        if (vk == 'C' || vk == 'X') {
            if (state_->selAnchor != static_cast<size_t>(-1)) {
                const size_t a = std::min(caret, state_->selAnchor);
                const size_t b = std::max(caret, state_->selAnchor);
                const size_t ca = state_->buffer.AlignDown(a);
                const size_t cbEnd = state_->buffer.AlignDown(b);
                const std::wstring text = Widen(state_->buffer.Slice(ca, cbEnd - ca));
                if (auto* cb = wui::ClipboardSystem::Get()) cb->SetText(text);
                state_->clipboardFromCells = false;
                state_->clipboardText = text;
                if (vk == 'X') {
                    state_->EditAt(a, b - a, "");
                    state_->caretColumn = -1;
                    caretRowRevision_ = ~0ULL;
                }
            }
            return true;
        }
        if (vk == 'V') {
            // A clipboard image has to become an attachment, which only the
            // host can do; text pasting stays here when no handler is installed.
            if (OnPaste) {
                OnPaste();
                return true;
            }
            if (auto* cb = wui::ClipboardSystem::Get()) {
                const std::wstring text = cb->GetText();
                if (!text.empty()) InsertText(wui::WideToUtf8(text));
            }
            return true;
        }
        // Typora-style list level controls also apply to the source pane.
        if (plainCtrl && vk == 0xDB) return listEdit(state_->HandleListIndent(true));
        if (plainCtrl && vk == 0xDD) return listEdit(state_->HandleListIndent(false));
        return false; // file accelerators belong to the host
    }

    const size_t rowCount = VisualRowCount();
    const size_t row = CaretRow();

    if (vk == wui::KeyLeft || vk == wui::KeyRight) {
        size_t target = caret;
        size_t targetRow = row;
        if (vk == wui::KeyRight) {
            if (caret < wrapRows_[row].end) {
                target = state_->buffer.NextCodePoint(caret);
            } else if (row + 1 < rowCount) {
                target = wrapRows_[row + 1].begin;
                targetRow = row + 1;
            } else {
                target = state_->buffer.NextCodePoint(caret);
            }
        } else {
            if (caret > wrapRows_[row].begin) {
                target = state_->buffer.PrevCodePoint(caret);
            } else if (row > 0) {
                target = wrapRows_[row - 1].end;
                targetRow = row - 1;
            } else {
                target = state_->buffer.PrevCodePoint(caret);
            }
        }
        MoveCaretTo(target, shift, targetRow);
        return true;
    }
    if (vk == wui::KeyHome || vk == wui::KeyEnd) {
        const WrapRow& wrapped = wrapRows_[row];
        MoveCaretTo(vk == wui::KeyHome ? wrapped.begin : wrapped.end, shift, row);
        return true;
    }
    if (vk == wui::KeyUp || vk == wui::KeyDown || vk == wui::KeyPageUp ||
        vk == wui::KeyPageDown) {
        const int preferred = state_->caretColumn >= 0
            ? state_->caretColumn
            : static_cast<int>(std::lround(CaretX(caret, palette) - textLeft));
        size_t targetRow = row;
        if (vk == wui::KeyUp) {
            if (row > 0) --targetRow;
        } else if (vk == wui::KeyDown) {
            if (row + 1 < rowCount) ++targetRow;
        } else {
            const int pageRows = std::max(1, static_cast<int>(
                Bounds().h / LineH() * 0.9f));
            const long long next = static_cast<long long>(row) +
                (vk == wui::KeyPageUp ? -static_cast<long long>(pageRows)
                                      : static_cast<long long>(pageRows));
            targetRow = static_cast<size_t>(std::clamp<long long>(
                next, 0, static_cast<long long>(rowCount - 1)));
        }
        if (targetRow != row) {
            const auto [target, x] = CharAtRow(targetRow, textLeft + preferred, palette);
            (void)x;
            MoveCaretTo(target, shift, targetRow);
        }
        state_->caretColumn = preferred;
        return true;
    }
    if (vk == wui::KeyBack && state_->selAnchor == static_cast<size_t>(-1) &&
        listEdit(state_->HandleListBackspace())) return true;
    if (vk == wui::KeyBack || vk == wui::KeyDelete) {
        size_t a = caret, b = caret;
        if (state_->selAnchor != static_cast<size_t>(-1)) {
            a = std::min(caret, state_->selAnchor);
            b = std::max(caret, state_->selAnchor);
        } else if (vk == wui::KeyBack && a > 0) {
            a = state_->buffer.PrevCodePoint(a);
        } else if (vk == wui::KeyDelete && b < state_->buffer.Size()) {
            b = state_->buffer.NextCodePoint(b);
        }
        if (b > a) {
            state_->EditAt(a, b - a, "");
            state_->caretColumn = -1;
            caretRowRevision_ = ~0ULL;
        }
        return true;
    }
    if (vk == wui::KeyReturn && listEdit(state_->HandleListEnter())) return true;
    if (vk == wui::KeyReturn) { InsertText("\n"); return true; }
    if (vk == wui::KeyTab && state_->selAnchor == static_cast<size_t>(-1) &&
        listEdit(state_->HandleListIndent(shift))) return true;
    if (vk == wui::KeyTab) { InsertText("    "); return true; }
    return false;
}

bool SourceEditorWidget::OnChar(wchar_t ch) {
    if (composition_.empty() && ch >= 0x20) {
        InsertText(wui::WideToUtf8(std::wstring(1, ch)));
        return true;
    }
    return false;
}

void SourceEditorWidget::SetComposition(const std::wstring& text) {
    if (composition_.empty() && state_->selAnchor != static_cast<size_t>(-1)) {
        // Starting an IME composition replaces the selection, like a normal
        // keystroke would; otherwise the preview is drawn after stale text.
        const size_t a = std::min(state_->caret, state_->selAnchor);
        const size_t b = std::max(state_->caret, state_->selAnchor);
        state_->EditAt(a, b - a, "");
        state_->caret = a;
        state_->caretColumn = -1;
        state_->selAnchor = static_cast<size_t>(-1);
        caretRowRevision_ = ~0ULL;
    }
    composition_ = text;
}
void SourceEditorWidget::CommitComposition(const std::wstring& text) {
    composition_.clear();
    if (!text.empty()) InsertText(wui::WideToUtf8(text));
}
void SourceEditorWidget::CancelComposition() { composition_.clear(); }

wui::CompositionCaret SourceEditorWidget::ImeCaret() const {
    const wui::ThemePalette palette{};
    float compW = 0.0f;
    for (wchar_t ch : composition_) compW += SourceCharWidth(ch);
    float remaining = compW;
    const float textLeft = Bounds().x + 8.0f;
    const float textRight = textLeft + WrapWidth();
    float x = CaretX(state_->caret, palette);
    size_t row = CaretRow();
    const size_t rowCount = VisualRowCount();
    // A long composition string follows the same wrap width as committed text.
    while (remaining > 0.0f && x + remaining > textRight && row + 1 < rowCount) {
        remaining -= std::max(1.0f, textRight - x);
        x = textLeft;
        ++row;
    }
    return {x + remaining, RowY(row), LineH()};
}

// ===========================================================================
// PreviewWidget
// ===========================================================================
PreviewWidget::PreviewWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

std::shared_ptr<const wui::Bitmap> PreviewWidget::LoadPreviewImage(const std::string& src) {
    namespace fs = std::filesystem;
    fs::path path = wui::Utf8ToWide(src);
    if (path.is_relative() && !state_->filePath.empty()) {
        path = fs::path(state_->filePath).parent_path() / path;
    }
    const std::string key = wui::WideToUtf8(path.wstring());
    const auto found = imageCache_.find(key);
    if (found != imageCache_.end()) return found->second;
    std::shared_ptr<const wui::Bitmap> bitmap;
    if (auto* images = wui::ImageService()) bitmap = images->Load(key);
    // Oldest-first eviction: a document that references dozens of screenshots must
    // not pin every decoded bitmap for as long as the tab stays open.
    while (imageOrder_.size() >= kMaxCachedImages) {
        imageCache_.erase(imageOrder_.front());
        imageOrder_.pop_front();
    }
    imageCache_[key] = bitmap;
    imageOrder_.push_back(key);
    return bitmap;
}

float PreviewWidget::PaintImage(wui::PaintCtx& ctx, const std::string& markup,
                                float y, float width) {
    const std::string src = ImageSource(markup);
    if (src.empty()) return -1.0f;
    const auto bitmap = LoadPreviewImage(src);
    const float left = TextLeft();
    if (!bitmap || !bitmap->Valid()) {
        ctx.DrawText(L"[图片无法加载] " + Widen(src),
                     wui::Rect{left, y, width, 22.0f}, Token(wui::Token::TextSecondary),
                     12.0f, wui::WeightNormal, wui::TextAlign::Left, kUi);
        return 26.0f;
    }

    float targetW = 0.0f;
    const std::string attrW = HtmlAttr(markup, "width");
    if (!attrW.empty()) {
        try { targetW = static_cast<float>(std::stoi(attrW)); } catch (...) { targetW = 0.0f; }
    }
    if (targetW <= 0.0f) targetW = static_cast<float>(bitmap->width);
    targetW = std::min(targetW, width);
    const float targetH = targetW * static_cast<float>(bitmap->height) /
                          static_cast<float>(bitmap->width);
    ctx.DrawBitmap(bitmap.get(), wui::Rect{left + (width - targetW) * 0.5f,
                                           y, targetW, targetH});
    return targetH + 12.0f;
}

float PreviewWidget::TextLeft() const {
    const float available = Bounds().w - kScrollbarW;
    if (state_->mode != Mode::Preview) return Bounds().x + 18.0f;
    const float column = std::max(120.0f, std::min(kA4ContentW, available - 64.0f));
    return Bounds().x + (available - column) * 0.5f + 18.0f;
}

float PreviewWidget::TextWidth() const {
    const float available = Bounds().w - kScrollbarW;
    if (state_->mode != Mode::Preview) return std::max(120.0f, available - 36.0f);
    // Same column as TextLeft and PaintBlock: using a narrower clamp here left
    // the right edge of the painted text column outside the clickable range.
    const float column = std::max(120.0f, std::min(kA4ContentW, available - 64.0f));
    return std::max(120.0f, column - 36.0f);
}

size_t PreviewWidget::RevealAt(size_t base) const {
    if (printing_) return static_cast<size_t>(-1);
    if (state_->mode == Mode::Source) return static_cast<size_t>(-1);
    // Only reveal while the preview is the focused editor (or in instant mode,
    // where the preview is always the editor). In split mode with the source
    // pane focused, the preview stays a clean rendered view.
    if (state_->mode == Mode::Split && !Focused()) return static_cast<size_t>(-1);
    return state_->caret >= base ? state_->caret - base : static_cast<size_t>(-1);
}

// Replays the painter's inline layout: same markup scan (ParseInline), same
// per-run fonts and the same word/character break rule as DrawSegments. Each
// returned Word carries the source byte range, the column it was painted at and
// the visual row it landed on, so hit-testing never has to guess the wrap again.
std::vector<PreviewWidget::EditRow::Word> PreviewWidget::LayoutWords(
    const std::string& source, size_t base, float width, float fontSize, int weight,
    const InlineRefs* refs, Theme theme, size_t revealAt) {
    std::vector<EditRow::Word> words;
    if (source.empty() || width <= 0.0f) return words;
    // LayoutSegments drops the line break that terminates a block before parsing.
    // Keeping it here made the painter and the hit-tester disagree: the newline
    // became an extra word whose end is the start of the next line, so a click in
    // the right-hand blank returned the next line's offset (and could even wrap
    // into a phantom visual row).
    size_t bodyEnd = source.size();
    while (bodyEnd > 0 && (source[bodyEnd - 1] == '\r' || source[bodyEnd - 1] == '\n')) {
        --bodyEnd;
    }
    const std::string body = source.substr(0, bodyEnd);
    int visual = 0;
    float x = 0.0f;
    for (const Segment& seg : ParseInline(body, refs, revealAt)) {
        if (seg.flags & 128) {
            // Mirrors DrawSegments: a formula is one atomic advance, measured
            // through the very cache the painter draws from.
            const wui::Color ink = wui::ResolveColor(Token(wui::Token::TextPrimary),
                                                     MakeThemePalette(theme));
            float mw = 0.0f, mh = 0.0f;
            if (!MeasureInlineMath(seg.text, fontSize, ink, &mw, &mh)) {
                mw = MeasureText(MathToDisplay(seg.text, false), fontSize, weight, kUi);
            }
            if (mw <= 0.0f) continue;
            if (x + mw > width && x > 0.0f) {
                x = 0.0f;
                ++visual;
            }
            EditRow::Word word;
            word.begin = base + seg.src.front();
            word.end = base + seg.srcEnd.back();
            word.x0 = x;
            word.x1 = x + mw;
            word.visual = visual;
            word.flags = seg.flags;
            word.dest = seg.dest;
            words.push_back(word);
            x += mw;
            continue;
        }
        const bool revealed = (seg.flags & jrim::kInlineRevealed) != 0;
        const int runWeight = (!revealed && (seg.flags & 1)) ? wui::WeightSemiBold : weight;
        const bool italic = !revealed && (seg.flags & 2) != 0;
        const std::wstring& family =
            ((seg.flags & 8) || revealed) ? kMono : kUi;
        size_t i = 0;
        while (i < seg.text.size()) {
            const WrapPiece p = NextWrapPiece(seg.text, i, x, fontSize, runWeight,
                                              family, width, italic);
            if (p.wrap) {
                x = 0.0f;
                ++visual;
                continue;
            }
            EditRow::Word word;
            word.begin = base + seg.src[i];
            word.end = base + seg.srcEnd[p.end - 1];
            word.x0 = x;
            word.x1 = x + p.width;
            word.visual = visual;
            word.flags = seg.flags;
            word.dest = seg.dest;
            words.push_back(word);
            x += p.width;
            i = p.end;
        }
    }
    return words;
}

std::vector<PreviewWidget::EditRow::Word> PreviewWidget::LayoutCellWords(
    const std::string& cellText, size_t base, float maxW, float fontSize, int weight,
    int align, float cellW, const InlineRefs* refs, Theme theme,
    size_t revealAt) const {
    std::vector<EditRow::Word> words = LayoutWords(
        cellText, base, maxW, fontSize, weight, refs, theme, revealAt);
    if (words.empty() || align < 0) return words;
    // Each visual row is aligned independently by its own painted width. Words'
    // x0/x1 are relative to the cell's content left edge, so the alignment offset
    // can be folded straight into them and every consumer (paint, caret, selection)
    // reads the same absolute column.
    int rows = 0;
    for (const auto& w : words) rows = std::max(rows, w.visual + 1);
    std::vector<float> rowW(static_cast<size_t>(rows), 0.0f);
    for (const auto& w : words) {
        rowW[static_cast<size_t>(w.visual)] =
            std::max(rowW[static_cast<size_t>(w.visual)], w.x1);
    }
    for (auto& w : words) {
        const float offset = CellAlignOffset(
            align, cellW, rowW[static_cast<size_t>(w.visual)]);
        w.x0 += offset;
        w.x1 += offset;
    }
    return words;
}

float PreviewWidget::CellWordColumn(const EditRow::Word& word, size_t offset,
                                    float fontSize, int weight) const {
    if (offset <= word.begin) return word.x0;
    if (offset >= word.end) return word.x1;
    const std::string text = state_->buffer.Slice(word.begin, word.end - word.begin);
    const bool revealed = (word.flags & jrim::kInlineRevealed) != 0;
    const bool mono = (word.flags & 8) || revealed;
    const bool italic = !revealed && (word.flags & 2) != 0;
    const int runWeight = (!revealed && (word.flags & 1)) ? wui::WeightSemiBold : weight;
    const std::wstring& family = mono ? kMono : kUi;
    const float scale = std::max(word.x1 - word.x0, 1.0f) /
                        std::max(MeasureText(Widen(text), fontSize, runWeight, family, italic), 1.0f);
    float x = word.x0;
    size_t i = 0;
    while (i < text.size()) {
        const size_t before = i;
        wchar_t ch = 0;
        if (!NextUtf8(text, i, ch)) break;
        x += MeasureText(std::wstring(1, ch), fontSize, runWeight, family, italic) * scale;
        if (i >= offset - word.begin) break;
        (void)before;
    }
    return x;
}

size_t PreviewWidget::CellCaretInWord(const EditRow::Word& word, float x,
                                      float fontSize, int weight) const {
    const std::string text = state_->buffer.Slice(word.begin, word.end - word.begin);
    const bool revealed = (word.flags & jrim::kInlineRevealed) != 0;
    const bool mono = (word.flags & 8) || revealed;
    const bool italic = !revealed && (word.flags & 2) != 0;
    const int runWeight = (!revealed && (word.flags & 1)) ? wui::WeightSemiBold : weight;
    const std::wstring& family = mono ? kMono : kUi;
    const float scale = std::max(word.x1 - word.x0, 1.0f) /
                        std::max(MeasureText(Widen(text), fontSize, runWeight, family, italic), 1.0f);
    float cur = word.x0;
    size_t i = 0;
    while (i < text.size()) {
        const size_t before = i;
        wchar_t ch = 0;
        if (!NextUtf8(text, i, ch)) break;
        cur += MeasureText(std::wstring(1, ch), fontSize, runWeight, family, italic) * scale;
        if (x < cur) return word.begin + before;
    }
    return word.end;
}

std::vector<std::pair<size_t, float>> PreviewWidget::WordBoundaries(
    const EditRow& row, const EditRow::Word& word) const {
    std::vector<std::pair<size_t, float>> out;
    const std::string text = state_->buffer.Slice(word.begin, word.end - word.begin);
    std::vector<size_t> offsets;   // byte offset of each glyph, relative to the word
    std::vector<float> advances;   // that glyph's advance when measured on its own
    float total = 0.0f;
    size_t i = 0;
    while (i < text.size()) {
        const size_t before = i;
        wchar_t ch = 0;
        if (!NextUtf8(text, i, ch)) break;
        const bool italic = ((word.flags & jrim::kInlineRevealed) == 0) &&
                            (word.flags & 2) != 0;
        const float advance = MeasureText(std::wstring(1, ch), row.fontSize, row.weight,
                                          row.mono ? kMono : kUi, italic);
        offsets.push_back(before);
        advances.push_back(advance);
        total += advance;
    }
    if (total <= 0.0f) {
        out.push_back({0, row.textLeft + word.x0});
        out.push_back({text.size(), row.textLeft + word.x1});
        return out;
    }
    // Scale the glyph-by-glyph widths onto the advance the painter actually gave
    // the whole word, so the boundaries match the painted glyphs.
    const float scale = std::max(word.x1 - word.x0, 1.0f) / total;
    float x = word.x0;
    out.push_back({0, row.textLeft + x});
    for (size_t k = 0; k < advances.size(); ++k) {
        x += advances[k] * scale;
        const size_t offset = k + 1 < offsets.size() ? offsets[k + 1] : text.size();
        out.push_back({offset, row.textLeft + x});
    }
    return out;
}

float PreviewWidget::WordColumn(const EditRow& row, const EditRow::Word& word,
                                size_t offset) const {
    if (offset <= word.begin) return row.textLeft + word.x0;
    if (offset >= word.end) return row.textLeft + word.x1;
    const size_t rel = offset - word.begin;
    float column = row.textLeft + word.x0;
    for (const auto& boundary : WordBoundaries(row, word)) {
        if (boundary.first > rel) break;
        column = boundary.second;
    }
    return column;
}

size_t PreviewWidget::CaretFromPoint(const wui::Point& p) const {
    const EditRow* hit = nullptr;
    for (const auto& row : editRows_) {
        if (p.y >= row.top && p.y < row.top + std::max(1.0f, row.height)) {
            hit = &row;
            break;
        }
    }
    if (!hit) return state_->caret;
    // contentEnd is the exact selectable range painted for this row. Clamping to
    // it keeps a same-line "$$x=1$$" from accepting a caret after the closing
    // marker; for ordinary rows it is simply the line end.
    const size_t end = std::min(state_->buffer.LineEnd(hit->line), hit->contentEnd);
    const size_t lineStart = state_->buffer.LineStart(hit->line);
    const size_t start = std::min(hit->contentStart, end);
    const float target = p.x - hit->textLeft;
    if (!hit->words.empty()) {
        // Which visual row the pointer is on. A wrapped paragraph packs several rows
        // into one EditRow, so the column is resolved inside that row only. The row's
        // height also carries a little bottom padding; a click there belongs to the
        // last visual row instead of falling off the end of the block.
        const float pitch = std::max(1.0f, hit->pitch);
        int visual = p.y > hit->top
            ? static_cast<int>((p.y - hit->top) / pitch) : 0;
        int maxVisual = 0;
        for (const auto& w : hit->words) maxVisual = std::max(maxVisual, w.visual);
        visual = std::clamp(visual, 0, maxVisual);
        const EditRow::Word* firstOnRow = nullptr;
        const EditRow::Word* lastOnRow = nullptr;
        const EditRow::Word* under = nullptr;
        for (const auto& w : hit->words) {
            if (w.visual != visual) continue;
            if (!firstOnRow) firstOnRow = &w;
            lastOnRow = &w;
            if (target >= w.x0 && target < w.x1) { under = &w; break; }
        }
        if (!firstOnRow) return end;
        if (target <= firstOnRow->x0) {
            // Clicking a leading marker (#, -, >, 1.) puts the caret before it; a click
            // left of a continuation row belongs to that row's first character.
            if (visual == 0 && firstOnRow->begin > lineStart) return lineStart;
            return firstOnRow->begin;
        }
        // Right of the last painted word: the final visual row belongs to the end
        // of the source line (trailing markup / an inline image or formula is
        // consumed by the inline parser, so its closing bytes are not a word);
        // an earlier wrapped row ends at its last painted word.
        if (!under) {
            return visual == maxVisual ? end : std::min(end, lastOnRow->end);
        }
        // Inside a word, snap to the glyph boundary nearest the pointer. The same
        // boundary table paints the highlight edges, so the caret and the band agree,
        // and rounding to the nearest edge keeps a drag from growing about a glyph
        // faster than the pointer moves.
        size_t best = 0;
        float bestDistance = std::numeric_limits<float>::max();
        for (const auto& boundary : WordBoundaries(*hit, *under)) {
            const float distance =
                std::abs((boundary.second - hit->textLeft) - target);
            if (distance < bestDistance) {
                bestDistance = distance;
                best = boundary.first;
            }
        }
        return std::min(end, under->begin + best);
    }
    // Rows without painted words (math, images) keep the plain single-line mapping.
    // Use the same family the painter used for this row: the expanded source of a
    // formula / Mermaid block is drawn in kMono, and measuring it with kUi made a
    // click land a different number of characters away from every other click.
    const std::wstring family = hit->mono ? kMono : kUi;
    const size_t lineLen = end > start ? end - start : 0;
    if (target <= 0.0f) return start > lineStart ? lineStart : start;
    const std::string line = state_->buffer.Slice(start, lineLen);
    std::wstring prefix;
    size_t i = 0;
    while (i < line.size()) {
        const size_t before = i;
        wchar_t ch = 0;
        if (!NextUtf8(line, i, ch)) break;
        prefix.push_back(ch);
        if (MeasureText(prefix, hit->fontSize, hit->weight, family) > target) {
            return start + before;
        }
    }
    return start + lineLen;
}

size_t PreviewWidget::TableSourceLine(const Hot& cell) const {
    if (cell.block >= state_->doc.blocks.size()) return static_cast<size_t>(-1);
    const Block& block = state_->doc.blocks[cell.block];
    if (block.kind != BlockKind::Table) return static_cast<size_t>(-1);
    const size_t line = cell.row == 0 ? block.lineBegin : block.lineBegin + 1 + cell.row;
    if (line >= block.lineEnd || line >= state_->buffer.LineCount()) return block.lineBegin;
    return line;
}

std::pair<size_t, size_t> PreviewWidget::TableCellContentRange(const Hot& cell) const {
    const size_t line = TableSourceLine(cell);
    if (line == static_cast<size_t>(-1)) return {0, 0};
    const size_t lineStart = state_->buffer.LineStart(line);
    const auto spans = TableCellSpans(state_->buffer.Line(line));
    if (spans.empty()) return {lineStart, lineStart};
    const size_t col = std::min(cell.col, spans.size() - 1);
    return {lineStart + spans[col].contentBegin, lineStart + spans[col].contentEnd};
}

size_t PreviewWidget::TableCellCaret(const Hot& cell, const wui::Point& p) const {
    const size_t line = TableSourceLine(cell);
    if (line == static_cast<size_t>(-1)) return CaretFromPoint(p);
    const size_t lineStart = state_->buffer.LineStart(line);
    const std::string source = state_->buffer.Line(line);
    const auto spans = TableCellSpans(source);
    if (spans.empty()) return lineStart;
    const TableGeom* geom = TableForBlock(cell.block);
    if (!geom || geom->colX.size() < 2 || cell.row < 0 ||
        cell.row >= geom->cells.size() || cell.col >= geom->cells[cell.row].size() ||
        geom->cells[cell.row][cell.col].words.empty()) {
        const size_t col = std::min(cell.col, spans.size() - 1);
        return lineStart + spans[col].contentBegin;
    }
    const CellWords& cw = geom->cells[cell.row][cell.col];
    int wrapped = 0;
    for (const auto& w : cw.words) wrapped = std::max(wrapped, w.visual);
    const float y = p.y - (cw.rowTop + cw.cellPadY);
    if (y > 0.0f) {
        wrapped = std::min(wrapped, static_cast<int>(y / cw.lineH));
    }
    const EditRow::Word* firstOnRow = nullptr;
    const EditRow::Word* lastOnRow = nullptr;
    for (const auto& w : cw.words) {
        if (w.visual != wrapped) continue;
        if (!firstOnRow) firstOnRow = &w;
        lastOnRow = &w;
    }
    if (!firstOnRow) return lineStart + spans[std::min(cell.col, spans.size() - 1)].contentBegin;
    if (p.x <= cw.cellLeft + firstOnRow->x0) return firstOnRow->begin;
    if (p.x > cw.cellLeft + lastOnRow->x1) return lastOnRow->end;
    for (const auto& w : cw.words) {
        if (w.visual != wrapped) continue;
        if (p.x < cw.cellLeft + w.x1) {
            return CellCaretInWord(w, p.x - cw.cellLeft, S(kTableCellSize), cw.weight);
        }
    }
    return lastOnRow->end;
}

void PreviewWidget::AddTableEditRows(const Block& block, float fallbackY, float fallbackHeight) {
    const size_t blockIndex = static_cast<size_t>(&block - state_->doc.blocks.data());
    const TableGeom* geom = TableForBlock(blockIndex);
    if (!geom || geom->rowY.empty()) {
        EditRow e;
        e.line = block.lineBegin;
        e.top = fallbackY;
        e.height = fallbackHeight;
        e.fontSize = S(kBodySize);
        e.weight = wui::WeightNormal;
        e.textLeft = TextLeft() + ListContentIndent(block);
        e.contentStart = block.contentStart;
        e.contentEnd = block.end;
        e.kind = BlockKind::Table;
        editRows_.push_back(e);
        return;
    }
    for (size_t visual = 0; visual <= geom->rows; ++visual) {
        const size_t line = visual == 0 ? block.lineBegin : block.lineBegin + 1 + visual;
        if (line >= block.lineEnd || line >= state_->buffer.LineCount()) continue;
        EditRow e;
        e.line = line;
        e.top = geom->rowY[visual];
        e.height = visual < geom->rowH.size() ? geom->rowH[visual] : S(kTableRowH);
        e.fontSize = S(kTableCellSize);
        e.weight = visual == 0 ? wui::WeightSemiBold : wui::WeightNormal;
        e.textLeft = geom->colX.empty()
            ? TextLeft() + S(kTableCellPadX)
            : geom->colX[0] + S(kTableCellPadX);
        e.contentStart = state_->buffer.LineStart(line);
        e.contentEnd = state_->buffer.LineEnd(line);
        e.kind = BlockKind::Table;
        const auto spans = TableCellSpans(state_->buffer.Line(line));
        if (!spans.empty()) e.contentStart += spans[0].contentBegin;
        editRows_.push_back(e);
    }
}

bool PreviewWidget::IsVerbatimEditing(const Block& block) const {
    if (printing_) return false; // 打印始终输出渲染态（公式图/Mermaid 图），不展开源码
    if (state_->activeVerbatim != block.lineBegin) return false;
    return block.kind == BlockKind::Math ||
           (block.kind == BlockKind::Code && block.language == "mermaid");
}

std::vector<std::pair<size_t, size_t>> PreviewWidget::VerbatimSpans(const Block& block,
                                                                   size_t maxLines) const {
    std::vector<std::pair<size_t, size_t>> spans;
    const size_t limit = state_->buffer.Size();
    if (block.kind == BlockKind::Code) {
        // A fenced block starts with its ``` / ~~~ line and may end with a
        // closing fence; an indented code block has neither, so every line of
        // its span is content (skipping the first dropped a single-line block
        // entirely, which left an empty grey box in the preview).
        size_t first = block.lineBegin + (block.fenced ? 1 : 0);
        size_t last = block.lineEnd;
        if (block.fenced && last > first) {
            const std::string fence = state_->buffer.Line(last - 1);
            if (fence.find("```") == 0 || fence.find("~~~") == 0) --last;
        }
        for (size_t line = first; line < last && line < state_->buffer.LineCount(); ++line) {
            if (maxLines != 0 && spans.size() >= maxLines) break;
            const size_t lineStart = state_->buffer.LineStart(line);
            const size_t prefix = block.fenced
                ? 0 : IndentedCodePrefix(state_->buffer.Line(line), block.listCol);
            const size_t a = std::min(lineStart + prefix, limit);
            const size_t b = std::min(state_->buffer.LineEnd(line), limit);
            if (b >= a) spans.emplace_back(a, b);
        }
        return spans;
    }
    if (block.kind != BlockKind::Math) return spans;
    for (size_t line = block.lineBegin; line < block.lineEnd; ++line) {
        if (line >= state_->buffer.LineCount()) break;
        if (maxLines != 0 && spans.size() >= maxLines) break;
        const size_t ls = state_->buffer.LineStart(line);
        size_t le = std::min(state_->buffer.LineEnd(line), limit);
        size_t a = ls;
        if (line == block.lineBegin) a = std::max(a, std::min(block.contentStart, limit));
        if (line + 1 == block.lineEnd) {
            const std::string text = state_->buffer.Line(line);
            // Skip the opening "$$" before looking for the closing one: a single
            // line "$$x=1$$" carries both markers on the same source line.
            const size_t from = line == block.lineBegin ? 2 : 0;
            const size_t close = text.find("$$", from);
            if (close != std::string::npos) le = std::min(le, ls + close);
        }
        if (le > a) spans.emplace_back(a, le);
    }
    if (spans.empty() && IsVerbatimEditing(block)) {
        // An emptied formula keeps one blank editable line between the "$$"
        // fences, so the expanded source editor does not collapse after the
        // user selects all and deletes it.
        const size_t line = std::min(block.lineBegin + 1,
                                     state_->buffer.LineCount() > 0
                                         ? state_->buffer.LineCount() - 1 : 0);
        const size_t pos = std::min(
            std::max(state_->buffer.LineStart(line), block.contentStart), limit);
        spans.emplace_back(pos, pos);
    }
    return spans;
}

std::vector<PreviewWidget::VerbatimVisualLine> PreviewWidget::WrapVerbatimSource(
    const Block& block, float maxW) const {
    std::vector<VerbatimVisualLine> out;
    constexpr size_t kMaxLineBytes = 64u * 1024u;
    constexpr size_t kMaxVisualLines = 20000u;
    for (const auto& span : VerbatimSpans(block, kMaxVisualLines)) {
        if (out.size() >= kMaxVisualLines) break;
        const size_t len = span.second > span.first ? span.second - span.first : 0;
        const std::string text = Utf8Prefix(
            state_->buffer.Slice(span.first, std::min(len, kMaxLineBytes)), kMaxLineBytes);
        const size_t line = state_->buffer.LineOf(span.first);
        const auto wraps = WrapCodeGlyphs(CodeGlyphs(text), S(kMonoSize), maxW);
        for (const auto& w : wraps) {
            if (out.size() >= kMaxVisualLines) break;
            out.push_back({line, span.first + w.byteBegin, span.first + w.byteEnd,
                           Widen(text.substr(w.byteBegin, w.byteEnd - w.byteBegin))});
        }
    }
    return out;
}

void PreviewWidget::AddVerbatimEditRows(const Block& block, float y, float height) {
    const bool editing = IsVerbatimEditing(block);
    const bool diagram = block.kind == BlockKind::Code && block.language == "mermaid";
    constexpr size_t kMaxCodeVisualLines = 20000u;
    // Plain non-editing code only shows the first 20k visual lines (PaintBlock
    // caps there too), so do not materialise spans for a million-line block.
    const bool plainCode = !editing && !diagram && block.kind == BlockKind::Code;
    const auto spans = VerbatimSpans(block, plainCode ? kMaxCodeVisualLines : 0u);
    if (spans.empty()) return;
    // While editing, source lines are painted on a plain 21 DIP pitch in the
    // upper half of the box. Otherwise the bands cover the rendered area so a
    // click can still put the caret on the right source line.
    float pitch = 0.0f;
    float top = y;
    const float listIndent = ListContentIndent(block);
    float textLeft = TextLeft() + listIndent;
    // Hit-testing only needs rows near the visible viewport; skipping the rest
    // keeps a giant code block from allocating an EditRow per source line.
    const float viewTop = Bounds().y - S(32.0f);
    const float viewBottom = Bounds().Bottom() + S(32.0f);
    const auto addRow = [&](EditRow&& e) {
        if (e.top + e.height >= viewTop && e.top <= viewBottom) {
            editRows_.push_back(std::move(e));
        }
    };
    if (editing) {
        pitch = S(21.0f);
        top = y + S(8.0f);
        // The expanded source is soft-wrapped by PaintBlock with the same
        // WrapVerbatimSource helper; give each visual line its own EditRow so
        // the caret, selection and hit-test land on the wrapped row painted.
        const float maxW = std::max(S(24.0f), TextWidth() - listIndent - S(12.0f));
        const auto visual = WrapVerbatimSource(block, maxW);
        for (size_t i = 0; i < visual.size(); ++i) {
            EditRow e;
            e.line = visual[i].line;
            e.top = top + pitch * static_cast<float>(i);
            e.height = pitch;
            e.pitch = pitch;
            e.fontSize = S(kMonoSize);
            e.weight = wui::WeightNormal;
            e.textLeft = textLeft;
            e.contentStart = visual[i].begin;
            e.contentEnd = visual[i].end;
            e.kind = block.kind;
            e.mono = true;
            addRow(std::move(e));
        }
        return;
    } else if (diagram || block.kind == BlockKind::Math) {
        pitch = std::max(S(4.0f), height / static_cast<float>(spans.size()));
    } else {
        pitch = S(21.0f);
        top = y + S(16.0f);
        textLeft += S(4.0f);
    }
    // Plain code blocks soft-wrap long lines; give each visual line its own
    // EditRow so clicking, arrow keys and selection land on the wrapped row
    // the painter actually drew. Use TextWidth() as PaintBlock's `avail`.
    if (!editing && !diagram && block.kind == BlockKind::Code) {
        constexpr size_t kMaxCodeLineBytes = 64u * 1024u;
        const float baseLeft = TextLeft();
        const float avail = std::max(120.0f,
            (Bounds().w - kScrollbarW) - (baseLeft - Bounds().x) * 2.0f - listIndent);
        const float maxW = std::max(S(24.0f), avail - S(12.0f));
        const float firstMaxW = std::max(S(24.0f),
            maxW - CodeTopButtonsWidth(block, state_->fontScale));
        const auto& layout = EnsureCodeLayout(block, maxW, firstMaxW, pitch);
        const float visFirstF = std::max(0.0f, (viewTop - top) / pitch);
        const float visLastF = std::min(static_cast<float>(layout.visualLines),
                                        (viewBottom - top) / pitch);
        if (visLastF > visFirstF && layout.lineCount > 0) {
            const size_t visFirst = static_cast<size_t>(visFirstF);
            const size_t visLast = std::min(layout.visualLines,
                static_cast<size_t>(std::ceil(visLastF)));
            const auto sourceAt = [&](size_t visual) {
                const auto it = std::upper_bound(layout.visualBefore.begin(),
                    layout.visualBefore.begin() + layout.lineCount, visual);
                return static_cast<size_t>(it - layout.visualBefore.begin()) - 1;
            };
            const size_t iFirst = sourceAt(visFirst);
            const size_t iLast = std::min(layout.lineCount - 1,
                sourceAt(visLast > 0 ? visLast - 1 : 0));
            size_t row = layout.visualBefore[iFirst];
            for (size_t i = iFirst; i <= iLast; ++i) {
                if (row >= kMaxCodeVisualLines) break;
                const size_t line = layout.firstLine + i;
                const size_t lineStart = state_->buffer.LineStart(line);
                const std::string raw = state_->buffer.Line(line);
                const size_t prefix = block.fenced ? 0 : IndentedCodePrefix(raw, block.listCol);
                const std::string text = Utf8Prefix(
                    prefix ? raw.substr(prefix) : raw, kMaxCodeLineBytes);
                const auto wraps = WrapCodeGlyphs(CodeGlyphs(text), S(kMonoSize),
                                                  i == 0 ? firstMaxW : maxW);
                for (const auto& wrap : wraps) {
                    if (row >= kMaxCodeVisualLines) break;
                    EditRow e;
                    e.line = line;
                    e.top = top + pitch * static_cast<float>(row);
                    e.height = pitch;
                    e.pitch = pitch;
                    e.fontSize = S(kMonoSize);
                    e.weight = wui::WeightNormal;
                    e.textLeft = textLeft;
                    e.contentStart = lineStart + prefix + wrap.byteBegin;
                    e.contentEnd = lineStart + prefix + wrap.byteEnd;
                    e.kind = block.kind;
                    e.mono = true;
                    addRow(std::move(e));
                    ++row;
                }
                if (top + pitch * static_cast<float>(row) > viewBottom) break;
            }
        }
        return;
    }
    for (size_t i = 0; i < spans.size(); ++i) {
        const float rowTop = top + pitch * static_cast<float>(i);
        if (rowTop > viewBottom) break;
        if (rowTop + pitch < viewTop) continue;
        EditRow e;
        e.line = state_->buffer.LineOf(spans[i].first);
        e.top = rowTop;
        e.height = pitch;
        e.pitch = pitch;
        e.fontSize = (block.kind == BlockKind::Math && !editing) ? S(16.0f) : S(kMonoSize);
        e.weight = wui::WeightNormal;
        e.textLeft = textLeft;
        e.contentStart = spans[i].first;
        e.contentEnd = spans[i].second;
        e.kind = block.kind;
        e.mono = true;
        addRow(std::move(e));
    }
}

const PreviewWidget::TableGeom* PreviewWidget::TableForBlock(size_t block) const {
    for (auto it = tables_.rbegin(); it != tables_.rend(); ++it) {
        if (it->block == block) return &*it;
    }
    return nullptr;
}

const PreviewWidget::TableGeom* PreviewWidget::TableAt(float x, float y) const {
    const wui::Point p{x, y};
    for (auto it = tables_.rbegin(); it != tables_.rend(); ++it) {
        if (it->rect.Contains(p)) return &*it;
    }
    return nullptr;
}

void PreviewWidget::SyncCaretView() {
    const size_t line = state_->buffer.LineOf(std::min(state_->caret, state_->buffer.Size()));
    const Block* block = state_->doc.BlockForLine(line);
    if (block && block->kind == BlockKind::Table) {
        const size_t blockIndex = static_cast<size_t>(block - state_->doc.blocks.data());
        const TableGeom* geom = TableForBlock(blockIndex);
        if (geom && !geom->rowY.empty() && geom->colX.size() >= 2) {
            const size_t visual = line == block->lineBegin
                ? 0 : line - block->lineBegin - 1;
            if (visual < geom->rowY.size()) {
                // The delimiter row has no painted cell. Park its caret at the
                // end of the header row instead of drawing it on top of the
                // header text: typing in the preview lands on that line after
                // the user finishes `| --- |`, and a caret floating in the
                // header looked like broken layout.
                const bool delimiter = line == block->lineBegin + 1;
                const size_t sourceLine = delimiter ? block->lineBegin : line;
                const size_t lineStart = state_->buffer.LineStart(sourceLine);
                const std::string source = state_->buffer.Line(sourceLine);
                const auto spans = TableCellSpans(source);
                size_t col = TableSpanForOffset(
                    spans, state_->caret >= lineStart ? state_->caret - lineStart : 0);
                if (delimiter && !spans.empty()) col = spans.size() - 1;
                if (!spans.empty()) {
                    const size_t cellCol = std::min(col, geom->colX.size() - 2);
                    const float caretH = S(kTableCellSize);
                    const size_t lo = lineStart + spans[col].contentBegin;
                    const size_t hi = lineStart + spans[col].contentEnd;
                    const size_t at = delimiter ? hi
                        : std::min(std::max(state_->caret, lo), hi);
                    if (visual < geom->cells.size() &&
                        cellCol < geom->cells[visual].size() &&
                        !geom->cells[visual][cellCol].words.empty()) {
                        const CellWords& cw = geom->cells[visual][cellCol];
                        // First word whose end is past the caret (half-open): a
                        // caret exactly on a wrapped-row boundary belongs to the
                        // next row's first word, not the previous row's trailing
                        // space, so the caret moves down with the visual row.
                        const EditRow::Word* hit = nullptr;
                        for (const auto& w : cw.words) {
                            if (at < w.end) { hit = &w; break; }
                        }
                        if (!hit) hit = &cw.words.back();
                        caretX_ = cw.cellLeft + (hit
                            ? CellWordColumn(*hit, at, S(kTableCellSize), cw.weight)
                            : 0.0f);
                        const int wrapped = hit && hit->visual > 0 ? hit->visual : 0;
                        caretY_ = cw.rowTop + cw.cellPadY +
                                  cw.lineH * static_cast<float>(wrapped) +
                                  (cw.lineH - caretH) * 0.5f;
                    } else {
                        caretX_ = geom->colX[cellCol] + S(kTableCellPadX);
                        caretY_ = geom->rowY[visual] + S(kTableCellPadY) +
                                  (S(kTableCellLineH) - caretH) * 0.5f;
                    }
                    // A long unbreakable token can still outgrow its column; clamp the
                    // caret to the painted cell so it never drifts into the next one.
                    const float cellRight = geom->colX[cellCol + 1] - S(kTableCellPadX);
                    caretX_ = std::min(caretX_, std::max(cellRight, geom->colX[cellCol]));
                    caretH_ = caretH;
                    return;
                }
            }
        }
    }
    const EditRow* row = nullptr;
    for (const auto& candidate : editRows_) {
        // A wrapped code line has several EditRows on the same source line:
        // pick the visual row whose byte range actually contains the caret.
        if (candidate.line == line && state_->caret >= candidate.contentStart &&
            state_->caret <= candidate.contentEnd) {
            row = &candidate;
            break;
        }
        if (!row && candidate.line == line) row = &candidate;
        // A caret sitting exactly on a line boundary can miss its row; fall back
        // to the painted row that starts above it instead of guessing geometry.
        if (candidate.line < line && (!row || candidate.line > row->line)) row = &candidate;
    }
    const size_t start = row ? std::min(row->contentStart, state_->caret)
                             : state_->buffer.LineStart(line);
    const size_t end = std::max(start, std::min(state_->caret, state_->buffer.LineEnd(line)));
    // A wrapped paragraph paints several visual rows inside one EditRow. Take the
    // caret's column and row from the painted words: measuring the whole prefix
    // instead put the caret on the block's first row (too high) and pushed it right
    // by every earlier row's text.
    if (row && !row->words.empty()) {
        const size_t caret = std::min(state_->caret, state_->buffer.Size());
        int visual = 0;
        float x = row->textLeft;
        for (const auto& w : row->words) {
            if (w.begin > caret) break;
            visual = w.visual;
            if (caret >= w.end) {
                x = row->textLeft + w.x1;
                continue;
            }
            // Same boundary table as the highlight, so the caret sits exactly on the
            // band edge instead of a measured prefix's worth away from it.
            x = WordColumn(*row, w, caret);
            break;
        }
        caretX_ = x;
        caretH_ = S(20.0f);
        caretY_ = row->top + std::max(1.0f, row->pitch) * static_cast<float>(visual) +
                  S(1.0f);
        return;
    }
    const std::wstring prefix = Widen(state_->buffer.Slice(start, end - start));
    // Take the typography from the row that was actually painted: looking the
    // block up again can return a block the paint already replaced (the parser
    // reruns after every keystroke), and the caret would then be sized for a
    // heading over a line still drawn as a paragraph.
    const float fontSize = row ? row->fontSize : S(kBodySize);
    const int weight = row ? row->weight : wui::WeightNormal;
    const float textLeft = row ? row->textLeft : TextLeft();
    caretX_ = textLeft + MeasureText(prefix, fontSize, weight,
                                     row && row->mono ? kMono : kUi);
    if (row && row->kind == BlockKind::Heading) {
        // Heading rows paint their glyphs centred inside a text box that is
        // shorter than the row (the row also carries 12 px of bottom padding),
        // so centre the caret on the text box, not on the whole row.
        const float boxH = UiLineHeight(fontSize) + S(4.0f);
        caretH_ = std::clamp(boxH * 0.6f, S(20.0f), S(34.0f));
        caretY_ = row->top + S(2.0f) + (boxH - caretH_) * 0.5f;
    } else {
        caretH_ = S(20.0f);
        caretY_ = row ? row->top + S(2.0f)
                      : Bounds().y + S(kPreviewTopPad) + state_->rows.Prefix(line) -
                        state_->previewScroll + S(2.0f);
    }
}

void PreviewWidget::DrawSelectionRows(wui::PaintCtx& ctx,
                                     const wui::ThemePalette& palette) const {
    const bool hasSelection = state_->selAnchor != static_cast<size_t>(-1) &&
                              state_->selAnchor != state_->caret;
    // Matches disappear with the find bar; marks are persistent annotations.
    const bool showMatches = state_->findOpen;
    const bool showMarks = !state_->findMarks.empty();
    if (!hasSelection && !showMatches && !showMarks) return;
    if ((showMatches || showMarks) && editRows_.empty()) return;

    auto paintRange = [&](size_t lo, size_t hi, const wui::Color& fill) {
        if (hi <= lo) return;
        for (const auto& row : editRows_) {
            if (row.kind == BlockKind::Table ||
                row.kind == BlockKind::HorizontalRule) {
                continue;
            }
            const float rowTop = row.top;
            const float rowBottom = row.top + std::max(1.0f, row.height);
            const size_t rowEnd = std::min(row.contentEnd, state_->buffer.Size());
            const size_t from = std::min(rowEnd, std::max(lo, row.contentStart));
            const size_t to = std::min(rowEnd, hi);
            if (to <= from) continue;

            if (row.words.empty()) {
                // Blocks without painted words (math source, images) keep one band
                // for the line. Offset the band by the text before `from` so a
                // partial selection starts where the caret actually is, not at the
                // left margin.
                const std::wstring family = row.mono ? kMono : kUi;
                const float before = MeasureText(
                    Widen(state_->buffer.Slice(row.contentStart, from - row.contentStart)),
                    row.fontSize, row.weight, family);
                const std::wstring span = Widen(state_->buffer.Slice(from, to - from));
                const float width = MeasureText(span, row.fontSize, row.weight, family);
                if (width > 0.0f) {
                    const float band = std::min(rowBottom - rowTop, std::max(
                        UiLineHeight(row.fontSize), row.pitch));
                    ctx.FillRect(wui::Rect{row.textLeft + before, rowTop, width, band}, fill);
                }
                continue;
            }

            // One band per contiguous run on a visual row. The bands are taken
            // straight from the layout that painted the text, so they cover every
            // wrapped row (and only those rows) whatever the column width is.
            const float pitch = std::max(1.0f, row.pitch);
            int bandVisual = -1;
            float bandX0 = 0.0f, bandX1 = 0.0f;
            size_t bandEnd = 0;
            const auto flushBand = [&]() {
                if (bandVisual < 0 || bandX1 <= bandX0) return;
                const float vTop = rowTop + pitch * static_cast<float>(bandVisual);
                const float vBottom = std::min(rowBottom, vTop + std::max(pitch,
                    UiLineHeight(row.fontSize)));
                if (vBottom > vTop) {
                    ctx.FillRect(wui::Rect{bandX0, vTop, bandX1 - bandX0, vBottom - vTop}, fill);
                }
            };
            for (const auto& w : row.words) {
                const size_t sFrom = std::max(from, w.begin);
                const size_t sTo = std::min(to, w.end);
                if (sTo <= sFrom) continue;
                // Partial words take their edge from the same boundary table as the
                // caret, so the band ends exactly where the caret sits.
                const float x0 = WordColumn(row, w, sFrom);
                const float x1 = WordColumn(row, w, sTo);
                if (x1 <= x0) continue;
                if (bandVisual != w.visual || w.begin > bandEnd || bandX1 < x0 - 0.5f) {
                    flushBand();
                    bandVisual = w.visual;
                    bandX0 = x0;
                }
                bandX1 = x1;
                bandEnd = sTo;
            }
            flushBand();
        }
    };

    if (hasSelection) {
        // The selection colour is intentionally translucent so the painted text
        // below remains readable; the rect is only a visual range marker.
        const wui::Color base = palette.colors[static_cast<int>(wui::Token::Selection)];
        const wui::Color highlight{base.r, base.g, base.b, 0.42f, wui::Token::None};
        // A drag can run backwards (anchor after the caret), so the range is ordered
        // first; comparing anchor > caret directly dropped every band on such a drag.
        paintRange(std::min(state_->selAnchor, state_->caret),
                   std::max(state_->selAnchor, state_->caret), highlight);
    }
    if (!showMatches && !showMarks) return;

    // Only ranges inside the rows that were just painted are worth drawing.
    size_t viewLo = static_cast<size_t>(-1);
    size_t viewHi = 0;
    for (const auto& row : editRows_) {
        if (row.kind == BlockKind::Table || row.kind == BlockKind::HorizontalRule) continue;
        viewLo = std::min(viewLo, row.contentStart);
        viewHi = std::max(viewHi, row.contentEnd);
    }
    if (viewHi <= viewLo) return;
    const auto paintIfVisible = [&](const std::pair<size_t, size_t>& m,
                                    const wui::Color& color) {
        if (m.second == 0) return;
        const size_t b = m.first;
        const size_t e = m.first + m.second;
        if (e <= viewLo || b >= viewHi) return;
        paintRange(std::max(b, viewLo), std::min(e, viewHi), color);
    };
    const SearchPalette colors = MakeSearchPalette(state_->theme);
    if (showMatches) {
        for (const auto& m : state_->findMatches) paintIfVisible(m, colors.match);
    }
    for (const auto& m : state_->findMarks) paintIfVisible(m, colors.mark);
    size_t activeBegin = 0;
    size_t activeEnd = 0;
    if (showMatches && ActiveMatchRange(*state_, activeBegin, activeEnd)) {
        paintIfVisible({activeBegin, activeEnd - activeBegin}, colors.current);
    }
}

float PreviewWidget::ContentHeight() const {
    EnsureFootnoteCache();
    float footnotes = 0.0f;
    if (!footnoteEntries_.empty()) {
        footnotes = S(40.0f) + S(30.0f) * static_cast<float>(footnoteEntries_.size());
    }
    return state_->rows.Total() + S(kPreviewTopPad) + footnotes;
}

void PreviewWidget::ApplyScroll(float value) {
    const float max = std::max(0.0f, ContentHeight() - Bounds().h);
    state_->previewScroll = std::clamp(value, 0.0f, max);
    bottomPasses_ = 0;
    if (state_->mode == Mode::Split && state_->scrollSync) {
        const float srcMax = std::max(0.0f,
            static_cast<float>(state_->buffer.LineCount()) * LineH() - Bounds().h);
        if (max > 0.0f && srcMax > 0.0f) {
            state_->sourceScroll = state_->previewScroll / max * srcMax;
        }
    }
}

void PreviewWidget::RevealLine(size_t line) {
    if (line >= state_->rows.Count()) return;
    revealLine_ = line;
    revealPasses_ = 0;
    // First guess from the heights measured so far; OnPaint re-aims as the
    // blocks between here and the target report their real height.
    const wui::Rect b = Bounds();
    const float max = std::max(0.0f, ContentHeight() - b.h);
    state_->previewScroll =
        std::clamp(state_->rows.Prefix(line) - 8.0f, 0.0f, max);
    Invalidate(wui::AffectsRender);
}

// Clickable language pill painted at the top-right of every code block. It is
// the preview's only way to change the fence info string (and so the syntax
// highlighting, or turn a block into a Mermaid diagram and back). The pill
// rectangle is recorded for hit-testing; the block index comes from the
// doc.blocks slot the painter was handed.
void PreviewWidget::DrawLanguageTag(wui::PaintCtx& ctx, const Block& block,
                                    float rightX, float topY) {
    if (printing_) return; // 纸面不画语言胶囊和「复制」按钮
    const size_t blockIndex =
        static_cast<size_t>(&block - state_->doc.blocks.data());
    const float pillH = S(17.0f);
    const float copyW = S(28.0f);
    wui::Rect copyBtn;
    if (block.fenced) {
        const std::wstring caption =
            (block.language.empty() ? std::wstring(L"纯文本") : Widen(block.language)) + L" ▾";
        const float tagSize = S(10.5f);
        const float pad = S(14.0f);
        const float tw = MeasureText(caption, tagSize, wui::WeightNormal, kMono);
        const wui::Rect pill{rightX - tw - pad, topY, tw + pad, pillH};
        const bool hot = hoverLang_ == blockIndex;
        ctx.FillRoundRect(pill, S(4.0f), Token(hot ? wui::Token::ControlFillHover
                                                : wui::Token::ControlFill));
        ctx.DrawText(caption, pill, Token(hot ? wui::Token::TextPrimary
                                              : wui::Token::TextSecondary),
                     tagSize, hot ? wui::WeightSemiBold : wui::WeightNormal,
                     wui::TextAlign::Center, kMono);
        langTags_.push_back(LangTag{blockIndex, pill});
        copyBtn = wui::Rect{pill.x - S(4.0f) - copyW, topY, copyW, pillH};
    } else {
        // An indented code block has no fence line to rewrite, so the language
        // pill (which edits that fence) is omitted; the copy button stays.
        copyBtn = wui::Rect{rightX - copyW, topY, copyW, pillH};
    }

    // "复制" button immediately to the left of the language pill, drawn as two
    // overlapping squares (the classic copy icon).
    const bool copied = copiedBlock_ == blockIndex;
    const bool copyHot = hoverCopy_ == blockIndex || copied;
    const wui::Color btnBg = Token(copyHot ? wui::Token::ControlFillHover
                                           : wui::Token::ControlFill);
    const wui::Color iconColor = Token(copied ? wui::Token::Accent
                                       : copyHot ? wui::Token::TextPrimary
                                                 : wui::Token::TextSecondary);
    ctx.FillRoundRect(copyBtn, S(4.0f), btnBg);
    const float sq = S(7.0f);
    const float off = S(2.5f);
    const float ix = copyBtn.x + (copyBtn.w - sq - off) * 0.5f;
    const float iy = copyBtn.y + (copyBtn.h - sq - off) * 0.5f;
    // Back square (top-left) and front square (bottom-right); the front one is
    // filled with the button background so the overlap reads cleanly.
    ctx.StrokeRect(wui::Rect{ix, iy, sq, sq}, iconColor, 1.0f, S(1.0f));
    ctx.FillRoundRect(wui::Rect{ix + off, iy + off, sq, sq}, S(1.0f), btnBg);
    ctx.StrokeRect(wui::Rect{ix + off, iy + off, sq, sq}, iconColor, 1.0f, S(1.0f));
    copyButtons_.push_back(CopyButton{blockIndex, copyBtn});
}

size_t PreviewWidget::LangTagAt(float x, float y) const {
    const wui::Point p{x, y};
    for (auto it = langTags_.rbegin(); it != langTags_.rend(); ++it) {
        if (it->rect.Contains(p)) return it->block;
    }
    return static_cast<size_t>(-1);
}

size_t PreviewWidget::CopyButtonAt(float x, float y) const {
    const wui::Point p{x, y};
    for (auto it = copyButtons_.rbegin(); it != copyButtons_.rend(); ++it) {
        if (it->rect.Contains(p)) return it->block;
    }
    return static_cast<size_t>(-1);
}

size_t PreviewWidget::TaskBoxAt(float x, float y) const {
    const wui::Point p{x, y};
    for (auto it = taskBoxes_.rbegin(); it != taskBoxes_.rend(); ++it) {
        if (!it->rect.Contains(p)) continue;
        // Resolve the block index from the source line painted at click time:
        // a background re-parse (e.g. the first toggle's EditAt) can shift
        // indices, so a cached index may point at the wrong block or past the
        // end, making one click look ignored until the next paint refreshes it.
        const Block* b = state_->doc.BlockForLine(it->line);
        if (b && b->kind == BlockKind::Task) {
            return static_cast<size_t>(b - state_->doc.blocks.data());
        }
    }
    return static_cast<size_t>(-1);
}

size_t PreviewWidget::DetailsHeaderAt(float x, float y) const {
    const wui::Point p{x, y};
    for (auto it = detailsHeaders_.rbegin(); it != detailsHeaders_.rend(); ++it) {
        if (it->rect.Contains(p)) return it->groupLine;
    }
    return static_cast<size_t>(-1);
}

bool PreviewWidget::HandleLinkClick(const wui::Point& p, bool ctrlDown) {
    if (!ctrlDown) return false;
    for (auto it = links_.rbegin(); it != links_.rend(); ++it) {
        if (it->url.empty() || !it->rect.Contains(p)) continue;
        if (OnOpenLink) OnOpenLink(it->url);
        return true;
    }
    return false;
}

PreviewWidget::Hot PreviewWidget::TableCellAt(float x, float y) const {
    Hot h{};
    const TableGeom* geom = TableAt(x, y);
    if (!geom) return h;
    h.block = geom->block;
    // Rows now have per-row heights (wrapped cells), so locate the row through
    // the painted row offsets instead of dividing by a constant height.
    size_t row = 0;
    if (geom->rowY.size() > 1) {
        const auto it = std::upper_bound(geom->rowY.begin(), geom->rowY.end(), y);
        if (it != geom->rowY.begin()) {
            row = static_cast<size_t>(it - geom->rowY.begin() - 1);
        }
        row = std::min(row, geom->rows);
    }
    h.row = row;
    for (size_t c = 0; c + 1 < geom->colX.size(); ++c) {
        if (x >= geom->colX[c] && x < geom->colX[c + 1]) { h.col = c; break; }
    }
    return h;
}

void PreviewWidget::OnContextMenu(const wui::Point& p) {
    if (const size_t langBlock = LangTagAt(p.x, p.y);
        langBlock != static_cast<size_t>(-1)) {
        if (OnCodeLanguageRequest) {
            OnCodeLanguageRequest(langBlock, p);
            return;
        }
    }
    const Hot cell = TableCellAt(p.x, p.y);
    if (cell.block != static_cast<size_t>(-1)) {
        state_->tableBlock = cell.block;
        state_->tableRow = cell.row;
        state_->tableCol = cell.col;
        const size_t r0 = std::min(state_->tableSelRow0, state_->tableSelRow1);
        const size_t r1 = std::max(state_->tableSelRow0, state_->tableSelRow1);
        const size_t c0 = std::min(state_->tableSelCol0, state_->tableSelCol1);
        const size_t c1 = std::max(state_->tableSelCol0, state_->tableSelCol1);
        if (!state_->tableSelActive || state_->tableSelBlock != cell.block ||
            cell.row < r0 || cell.row > r1 || cell.col < c0 || cell.col > c1) {
            state_->tableSelActive = true;
            state_->tableTextSel = false;
            crossedTableBorder_ = false;
            state_->tableSelBlock = cell.block;
            state_->tableSelRow0 = state_->tableSelRow1 = cell.row;
            state_->tableSelCol0 = state_->tableSelCol1 = cell.col;
            if (state_->mode == Mode::Preview || state_->mode == Mode::Split) {
                state_->caret = TableCellCaret(cell, p);
                state_->selAnchor = static_cast<size_t>(-1);
                SyncCaretView();
            }
        }
        Invalidate(wui::AffectsRender);
        if (OnTableContextMenuRequest) {
            OnTableContextMenuRequest(p);
            return;
        }
    } else {
        state_->tableSelActive = false;
        state_->tableTextSel = false;
        // The insert menu edits at the caret, so move it to the right-clicked
        // spot (same mapping a left-click uses) before asking the host to show it.
        if (state_->mode != Mode::Source && p.x >= TextLeft() &&
            p.x <= TextLeft() + TextWidth()) {
            state_->caret = CaretFromPoint(p);
            state_->selAnchor = static_cast<size_t>(-1);
            state_->activeVerbatim = static_cast<size_t>(-1);
            SyncCaretView();
            Invalidate(wui::AffectsRender);
        }
    }
    if (OnContextMenuRequest) OnContextMenuRequest(p);
}

void PreviewWidget::OnPointerDown(const wui::Point& p) {
    copiedBlock_ = static_cast<size_t>(-1); // dismiss any previous "已复制" feedback
    if (InScrollbar(Bounds(), p, ContentHeight())) {
        const ScrollGeom g = ScrollGeomFor(Bounds(), state_->previewScroll, ContentHeight());
        if (g.thumb.Contains(p)) {
            scrolling_ = true;
            dragStartY_ = p.y;
            dragStartScroll_ = state_->previewScroll;
        } else {
            const float page = Bounds().h * 0.85f;
            ApplyScroll(state_->previewScroll + (p.y < g.thumb.y ? -page : page));
            Invalidate(wui::AffectsRender);
        }
        return;
    }
    // Ctrl+click on a rendered link opens it in the system browser; the click
    // must not move the caret or start a selection. Plain clicks fall through to
    // the caret path so the link text stays editable.
    const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (HandleLinkClick(p, ctrlDown)) return;
    // A click on a code block's language pill opens the language picker; it
    // must not move the caret or start a selection inside the block.
    if (const size_t langBlock = LangTagAt(p.x, p.y);
        langBlock != static_cast<size_t>(-1)) {
        if (OnCodeLanguageRequest) OnCodeLanguageRequest(langBlock, p);
        return;
    }
    // A click on the "复制" button copies the block's source (fences excluded)
    // to the clipboard without moving the caret or starting a selection.
    if (const size_t copyBlock = CopyButtonAt(p.x, p.y);
        copyBlock != static_cast<size_t>(-1) &&
        copyBlock < state_->doc.blocks.size()) {
        const Block& block = state_->doc.blocks[copyBlock];
        if (block.kind == BlockKind::Code) {
            const auto spans = VerbatimSpans(block);
            if (!spans.empty()) {
                const size_t from = spans.front().first;
                const size_t to = std::min(spans.back().second, state_->buffer.Size());
                const std::wstring text =
                    to > from ? wui::Utf8ToWide(state_->buffer.Slice(from, to - from))
                              : std::wstring{};
                if (auto* cb = wui::ClipboardSystem::Get()) cb->SetText(text);
                state_->clipboardText = text;
                copiedBlock_ = copyBlock;
                Invalidate(wui::AffectsRender);
            }
        }
        return;
    }
    // A click on a task checkbox toggles `[ ]` / `[x]` in the source; leave the
    // caret and selection alone.
    if (const size_t taskBlock = TaskBoxAt(p.x, p.y);
        taskBlock != static_cast<size_t>(-1)) {
        if (state_->ToggleTask(taskBlock)) {
            Invalidate(wui::AffectsRender);
        }
        return;
    }
    // Clicking a <details> summary header folds or unfolds the group; the body
    // rows (and their hit targets) are rebuilt from the new row heights.
    if (const size_t groupLine = DetailsHeaderAt(p.x, p.y);
        groupLine != static_cast<size_t>(-1)) {
        if (state_->ToggleDetails(groupLine)) {
            Invalidate(wui::AffectsRender);
        }
        return;
    }
    const Hot cell = TableCellAt(p.x, p.y);
    if (cell.block != static_cast<size_t>(-1)) {
        state_->tableBlock = cell.block;
        state_->tableRow = cell.row;
        state_->tableCol = cell.col;
        state_->tableSelActive = true;
        state_->tableTextSel = false;
        crossedTableBorder_ = false;
        state_->tableSelBlock = cell.block;
        state_->tableSelRow0 = state_->tableSelRow1 = cell.row;
        state_->tableSelCol0 = state_->tableSelCol1 = cell.col;
        if (state_->mode == Mode::Preview || state_->mode == Mode::Split) {
            state_->caret = TableCellCaret(cell, p);
            state_->selAnchor = static_cast<size_t>(-1);
            state_->activeVerbatim = static_cast<size_t>(-1);
            SyncCaretView();
            selecting_ = true;
        }
        Invalidate(wui::AffectsRender);
        return;
    }
    state_->tableSelActive = false;
    state_->tableTextSel = false;
    crossedTableBorder_ = false;
    if ((state_->mode == Mode::Preview || state_->mode == Mode::Split) &&
        p.x >= TextLeft() && p.x <= TextLeft() + TextWidth()) {
        state_->caret = CaretFromPoint(p);
        state_->selAnchor = static_cast<size_t>(-1);
        // A click on a formula or diagram opens its source editor; clicking any
        // other block collapses it back to the rendered result.
        const size_t line = state_->buffer.LineOf(
            std::min(state_->caret, state_->buffer.Size()));
        const Block* clicked = state_->doc.BlockForLine(line);
        const bool verbatim = clicked &&
            (clicked->kind == BlockKind::Math ||
             (clicked->kind == BlockKind::Code && clicked->language == "mermaid"));
        state_->activeVerbatim = verbatim ? clicked->lineBegin : static_cast<size_t>(-1);
        SyncCaretView();
        selecting_ = true;
        Invalidate(wui::AffectsRender);
    }
}

void PreviewWidget::OnPointerUp(const wui::Point& p) {
    (void)p;
    if (selecting_) { selecting_ = false; Invalidate(wui::AffectsRender); }
    if (scrolling_) { scrolling_ = false; Invalidate(wui::AffectsRender); }
}

void PreviewWidget::OnPointerMove(const wui::Point& p) {
    if (scrolling_) {
        const ScrollGeom g = ScrollGeomFor(Bounds(), dragStartScroll_, ContentHeight());
        const float travel = std::max(1.0f, Bounds().h - g.thumb.h);
        ApplyScroll(dragStartScroll_ + (p.y - dragStartY_) * g.max / travel);
        Invalidate(wui::AffectsRender);
        return;
    }
    if (selecting_ && (state_->mode == Mode::Preview || state_->mode == Mode::Split)) {
        const TableGeom* dragTable = TableForBlock(state_->tableSelBlock);
        if (state_->tableSelActive && dragTable &&
            dragTable->rect.w > 0.0f && dragTable->rect.h > 0.0f) {
            // Dragging across cells selects a rectangular range; clamp to the
            // table so pulling past an edge still lands on the nearest cell.
            const float cx = std::clamp(p.x, dragTable->rect.x + 0.5f,
                                        dragTable->rect.Right() - 0.5f);
            const float cy = std::clamp(p.y, dragTable->rect.y + 0.5f,
                                        dragTable->rect.Bottom() - 0.5f);
            const Hot cell = TableCellAt(cx, cy);
            if (cell.block != static_cast<size_t>(-1)) {
                const bool atStart = cell.row == state_->tableSelRow0 &&
                                     cell.col == state_->tableSelCol0;
                if (atStart && !crossedTableBorder_) {
                    // No cell border was crossed: select characters inside the
                    // cell the press started in, clamped to that cell's text so
                    // the range can never include a '|' or a neighbour's words.
                    const Hot start{state_->tableSelBlock, state_->tableSelRow0,
                                    state_->tableSelCol0};
                    const auto [lo, hi] = TableCellContentRange(start);
                    if (!state_->tableTextSel) {
                        state_->tableTextSel = true;
                        state_->selAnchor = std::clamp(state_->caret, lo, hi);
                    } else {
                        state_->selAnchor = std::clamp(state_->selAnchor, lo, hi);
                    }
                    const size_t before = state_->caret;
                    state_->caret = std::clamp(
                        TableCellCaret(cell, wui::Point{cx, cy}), lo, hi);
                    if (state_->caret != before) {
                        SyncCaretView();
                        Invalidate(wui::AffectsRender);
                    }
                } else {
                    // A border was crossed: from here on this is a cell-range
                    // drag, even if the pointer returns to the starting cell.
                    if (!crossedTableBorder_) {
                        crossedTableBorder_ = true;
                        state_->tableTextSel = false;
                        state_->selAnchor = static_cast<size_t>(-1);
                    }
                    if (cell.row != state_->tableSelRow1 || cell.col != state_->tableSelCol1) {
                        state_->tableSelRow1 = cell.row;
                        state_->tableSelCol1 = cell.col;
                        Invalidate(wui::AffectsRender);
                    }
                }
                return;
            }
        }
        if (state_->selAnchor == static_cast<size_t>(-1)) {
            state_->selAnchor = state_->caret;
        }
        const size_t before = state_->caret;
        if (p.x >= TextLeft() && p.x <= TextLeft() + TextWidth()) {
            const Hot cell = TableCellAt(p.x, p.y);
            state_->caret = cell.block != static_cast<size_t>(-1)
                ? TableCellCaret(cell, p)
                : CaretFromPoint(p);
        } else {
            // Extend to the nearest edge instead of freezing the drag once the
            // pointer leaves the text column.
            state_->caret = p.x < TextLeft() ? 0 : state_->buffer.Size();
        }
        if (state_->caret != before) {
            SyncCaretView();
            Invalidate(wui::AffectsRender);
        }
        return;
    }
    Hot h = TableCellAt(p.x, p.y);
    if (h.row != hover_.row || h.col != hover_.col || h.block != hover_.block) {
        hover_ = h;
        Invalidate(wui::AffectsRender);
    }
    const size_t lang = LangTagAt(p.x, p.y);
    if (lang != hoverLang_) {
        hoverLang_ = lang;
        Invalidate(wui::AffectsRender);
    }
    const size_t copy = CopyButtonAt(p.x, p.y);
    if (copy != hoverCopy_) {
        hoverCopy_ = copy;
        Invalidate(wui::AffectsRender);
    }
    const size_t task = TaskBoxAt(p.x, p.y);
    if (task != hoverTask_) {
        hoverTask_ = task;
        Invalidate(wui::AffectsRender);
    }
}

bool PreviewWidget::OnPointerWheel(float deltaLines) {
    ApplyScroll(state_->previewScroll - deltaLines * 36.0f);
    Invalidate(wui::AffectsRender);
    return true;
}

bool PreviewWidget::OnKeyDown(int vk, int modifiers) {
    // Source mode has no editable preview; Home/End there only page the scroll.
    // In split mode the preview is editable too, but only while it has focus.
    if (state_->mode == Mode::Source) {
        if (vk == wui::KeyHome) { ApplyScroll(0.0f); return true; }
        if (vk == wui::KeyEnd) {
            ApplyScroll(std::numeric_limits<float>::max());
            return true;
        }
        return false;
    }
    if (!composition_.empty()) return true;

    const auto commit = [&](size_t offset, size_t remove, const std::string& insert) {
        state_->EditAt(offset, remove, insert);
        state_->caret = offset + insert.size();
        state_->selAnchor = static_cast<size_t>(-1);
        SyncCaretView();
        Invalidate(wui::AffectsRender);
        return true;
    };
    const bool plainCtrl = (modifiers & wui::ModCtrl) != 0 &&
                           (modifiers & (wui::ModShift | wui::ModAlt)) == 0;
    const auto listEdit = [&](bool ok) {
        if (!ok) return false;
        SyncCaretView();
        Invalidate(wui::AffectsRender);
        return true;
    };
    // Typora-style list level controls: Ctrl+[ / Ctrl+] and Tab / Shift+Tab.
    // Non-list lines fall through to the global Outdent / Indent commands.
    if (plainCtrl && vk == 0xDB) return listEdit(state_->HandleListIndent(true));
    if (plainCtrl && vk == 0xDD) return listEdit(state_->HandleListIndent(false));
    if (vk == wui::KeyTab && (modifiers & wui::ModCtrl) == 0) {
        return listEdit(state_->HandleListIndent((modifiers & wui::ModShift) != 0));
    }
    // Backspace / Delete first remove the whole selection when one is active
    // (whether it was dragged in the preview or selected with Ctrl+A), rather
    // than deleting a single code point at the caret and leaving the rest.
    if ((vk == wui::KeyBack || vk == wui::KeyDelete) &&
        state_->selAnchor != static_cast<size_t>(-1)) {
        const size_t a = std::min(state_->caret, state_->selAnchor);
        const size_t b = std::max(state_->caret, state_->selAnchor);
        if (b > a) return commit(a, b - a, "");
    }
    if (vk == wui::KeyBack && state_->selAnchor == static_cast<size_t>(-1) &&
        listEdit(state_->HandleListBackspace())) return true;
    if (vk == wui::KeyBack && state_->caret > 0) {
        const size_t prev = state_->buffer.PrevCodePoint(state_->caret);
        return commit(prev, state_->caret - prev, "");
    }
    if (vk == wui::KeyDelete && state_->caret < state_->buffer.Size()) {
        const size_t next = state_->buffer.NextCodePoint(state_->caret);
        return commit(state_->caret, next - state_->caret, "");
    }
    if (vk == wui::KeyReturn && listEdit(state_->HandleListEnter())) return true;
    if (vk == wui::KeyReturn) return commit(state_->caret, 0, "\n");
    if (vk == wui::KeyLeft && state_->caret > 0) {
        state_->caret = state_->buffer.PrevCodePoint(state_->caret);
        state_->selAnchor = static_cast<size_t>(-1);
        SyncCaretView(); Invalidate(wui::AffectsRender); return true;
    }
    if (vk == wui::KeyRight && state_->caret < state_->buffer.Size()) {
        state_->caret = state_->buffer.NextCodePoint(state_->caret);
        state_->selAnchor = static_cast<size_t>(-1);
        SyncCaretView(); Invalidate(wui::AffectsRender); return true;
    }
    if (vk == wui::KeyHome || vk == wui::KeyEnd) {
        const size_t line = state_->buffer.LineOf(state_->caret);
        size_t start = state_->buffer.LineStart(line);
        for (const auto& row : editRows_) {
            if (row.line == line) { start = row.contentStart; break; }
        }
        state_->caret = vk == wui::KeyHome ? start : state_->buffer.LineEnd(line);
        state_->selAnchor = static_cast<size_t>(-1);
        SyncCaretView(); Invalidate(wui::AffectsRender); return true;
    }
    if (vk == wui::KeyUp || vk == wui::KeyDown) {
        const size_t line = state_->buffer.LineOf(state_->caret);
        const EditRow* current = nullptr;
        for (const auto& row : editRows_) {
            if (row.line == line) { current = &row; break; }
        }
        const size_t from = current ? std::min(current->contentStart, state_->caret)
                                    : state_->buffer.LineStart(line);
        const std::string prefix = state_->buffer.Slice(from, state_->caret - from);
        const size_t column = ColumnForOffset(prefix, prefix.size());

        const size_t target = vk == wui::KeyUp
            ? (line == 0 ? 0 : line - 1)
            : std::min(line + 1, state_->buffer.LineCount() - 1);
        const EditRow* next = nullptr;
        for (const auto& row : editRows_) {
            if (row.line == target) { next = &row; break; }
        }
        const size_t start = next ? std::min(next->contentStart, state_->buffer.LineEnd(target))
                                  : state_->buffer.LineStart(target);
        const std::string row = state_->buffer.Slice(start, state_->buffer.LineEnd(target) - start);
        state_->caret = start + std::min(row.size(), ByteOffsetForColumn(row, column));
        state_->selAnchor = static_cast<size_t>(-1);
        SyncCaretView(); Invalidate(wui::AffectsRender); return true;
    }
    if ((modifiers & wui::ModCtrl) && vk == 0x41) { // Ctrl+A
        state_->tableSelActive = false;
        state_->tableTextSel = false;
        // With a formula / Mermaid source editor expanded, "select all" targets
        // just that source (fences excluded): Backspace then empties the source
        // while keeping the block and its editing height intact.
        const Block* verbatim = nullptr;
        for (const auto& b : state_->doc.blocks) {
            if (b.lineBegin == state_->activeVerbatim && IsVerbatimEditing(b)) {
                verbatim = &b;
                break;
            }
        }
        if (verbatim) {
            const auto spans = VerbatimSpans(*verbatim);
            if (!spans.empty()) {
                state_->selAnchor = std::min(spans.front().first, state_->buffer.Size());
                state_->caret = std::min(spans.back().second, state_->buffer.Size());
                Invalidate(wui::AffectsRender);
                return true;
            }
        }
        state_->caret = state_->buffer.Size();
        state_->selAnchor = 0;
        Invalidate(wui::AffectsRender);
        return true;
    }
    return false;
}

bool PreviewWidget::OnChar(wchar_t ch) {
    if (state_->mode == Mode::Source || !Focused()) return false;
    if (ch < 0x20 || !composition_.empty()) return false;
    const std::string utf8 = wui::WideToUtf8(std::wstring(1, ch));
    const size_t a = state_->selAnchor == static_cast<size_t>(-1)
        ? state_->caret : std::min(state_->caret, state_->selAnchor);
    const size_t b = state_->selAnchor == static_cast<size_t>(-1)
        ? state_->caret : std::max(state_->caret, state_->selAnchor);
    state_->EditAt(a, b - a, utf8);
    state_->selAnchor = static_cast<size_t>(-1);
    SyncCaretView();
    Invalidate(wui::AffectsRender);
    return true;
}

void PreviewWidget::CompositionFont(float& size, int& weight) const {
    size = S(kBodySize);
    weight = wui::WeightNormal;
    const size_t line = state_->buffer.LineOf(std::min(state_->caret, state_->buffer.Size()));
    const Block* block = state_->doc.BlockForLine(line);
    if (block && block->kind == BlockKind::Heading && HeadingStyleValid(*state_, *block)) {
        size = S(HeadingFontSize(block->level));
        weight = wui::WeightSemiBold;
    }
}

wui::CompositionCaret PreviewWidget::ImeCaret() const {
    float compSize = S(kBodySize);
    int compWeight = wui::WeightNormal;
    CompositionFont(compSize, compWeight);
    const float compW = composition_.empty()
        ? 0.0f : MeasureText(composition_, compSize, compWeight, kUi);
    return {caretX_ + compW, caretY_, caretH_};
}

void PreviewWidget::SetComposition(const std::wstring& text) {
    composition_ = text;
    Invalidate(wui::AffectsRender);
}

void PreviewWidget::CommitComposition(const std::wstring& text) {
    composition_.clear();
    if (state_->mode == Mode::Source || text.empty()) return;
    const std::string utf8 = wui::WideToUtf8(text);
    state_->EditAt(state_->caret, 0, utf8);
    state_->selAnchor = static_cast<size_t>(-1);
    SyncCaretView();
    Invalidate(wui::AffectsRender);
}

void PreviewWidget::CancelComposition() {
    composition_.clear();
    Invalidate(wui::AffectsRender);
}

const PreviewWidget::CodeLayoutEntry& PreviewWidget::EnsureCodeLayout(
    const Block& block, float maxW, float firstMaxW, float codeLineH) {
    const size_t blockIndex = static_cast<size_t>(&block - state_->doc.blocks.data());
    const uint64_t revision = state_->doc.revision;
    for (auto it = codeCache_.begin(); it != codeCache_.end(); ++it) {
        if (it->block == blockIndex && it->revision == revision &&
            it->maxW == maxW && it->firstMaxW == firstMaxW &&
            it->codeLineH == codeLineH) {
            codeCache_.splice(codeCache_.begin(), codeCache_, it);
            return codeCache_.front();
        }
    }

    constexpr size_t kMaxCodeLineBytes = 64u * 1024u;
    constexpr size_t kMaxCodeVisualLines = 20000u;
    size_t first = block.lineBegin + (block.fenced ? 1 : 0);
    size_t last = block.lineEnd;
    if (block.fenced && last > first) {
        const std::string fence = state_->buffer.Line(last - 1);
        if (fence.find("```") == 0 || fence.find("~~~") == 0) --last;
    }
    const size_t lines = last > first ? last - first : 0;
    const Lang lang = LangFromString(block.language);

    CodeLayoutEntry e;
    e.block = blockIndex;
    e.revision = revision;
    e.maxW = maxW;
    e.firstMaxW = firstMaxW;
    e.codeLineH = codeLineH;
    e.firstLine = first;
    e.lineCount = lines;
    e.visualBefore.assign(lines + 1, 0);
    e.commentBefore.assign(lines + 1, 0);
    bool inComment = false;
    size_t visual = 0;
    for (size_t i = 0; i < lines; ++i) {
        e.visualBefore[i] = visual;
        e.commentBefore[i] = inComment ? 1 : 0;
        if (visual >= kMaxCodeVisualLines) continue;
        const std::string rawLine = state_->buffer.Line(first + i);
        const size_t prefix = block.fenced ? 0 : IndentedCodePrefix(rawLine, block.listCol);
        const std::string line = Utf8Prefix(
            prefix ? rawLine.substr(prefix) : rawLine, kMaxCodeLineBytes);
        const auto wraps = WrapCodeGlyphs(CodeGlyphs(line), S(kMonoSize),
                                          i == 0 ? firstMaxW : maxW);
        visual += std::min(wraps.size(), kMaxCodeVisualLines - visual);
        HighlightLine(Widen(line), lang, inComment);
    }
    e.visualBefore[lines] = visual;
    e.commentBefore[lines] = inComment ? 1 : 0;
    e.visualLines = visual;

    codeCache_.push_front(std::move(e));
    // Keep the two most recent large code layouts even when intervening small
    // blocks push the list over the LRU limit: re-measuring a 30,000-line block
    // after a long scroll jump is still visible as a dropped frame.
    while (codeCache_.size() > 12) {
        size_t bigKept = 0;
        auto victim = codeCache_.end();
        for (auto it = std::prev(codeCache_.end()); ; --it) {
            if (it->lineCount < 2000 || bigKept >= 2) { victim = it; break; }
            ++bigKept;
            if (it == codeCache_.begin()) break;
        }
        if (victim == codeCache_.end()) break;
        codeCache_.erase(victim);
    }
    return codeCache_.front();
}

float PreviewWidget::PaintBlock(wui::PaintCtx& ctx, const wui::ThemePalette& palette,
                                const Block& block, float y, float width,
                                const InlineRefs* refs, float viewportTop,
                                float viewportBottom, bool measureOnly) {
    const Theme theme = state_->theme;
    const float baseLeft = TextLeft();
    const float listIndent = ListContentIndent(block);
    const float left = baseLeft + listIndent;
    const float avail = std::max(120.0f,
        width - (baseLeft - Bounds().x) * 2.0f - listIndent);
    // Do not copy every block's source up front: code/table/mermaid blocks can
    // be megabytes, and most branches below only need one small slice.
    const auto sourceText = [&]() {
        const size_t len = block.end > block.contentStart
            ? block.end - block.contentStart : 0;
        return state_->buffer.Slice(block.contentStart, len);
    };

    BlockKind kind = block.kind;
    if (kind == BlockKind::Heading && !HeadingStyleValid(*state_, block)) {
        kind = BlockKind::Paragraph;
    }
    switch (kind) {
        case BlockKind::DetailsTag:
            return 0.0f;
        case BlockKind::DetailsSummary: {
            const Doc::DetailsGroup* group = nullptr;
            if (block.details >= 0 &&
                static_cast<size_t>(block.details) < state_->doc.details.size()) {
                group = &state_->doc.details[static_cast<size_t>(block.details)];
            }
            const bool open = group && group->open;
            const float triW = S(18.0f);
            ctx.DrawText(open ? L"▾" : L"▸",
                         wui::Rect{left, y, triW, LinePitch()},
                         Token(wui::Token::TextSecondary), S(kBodySize),
                         wui::WeightSemiBold, wui::TextAlign::Left, kUi);
            std::string summary;
            if (block.summaryEnd >= block.summaryBegin &&
                block.summaryEnd <= state_->buffer.Size()) {
                summary = state_->buffer.Slice(block.summaryBegin,
                                               block.summaryEnd - block.summaryBegin);
            }
            if (summary.find_first_not_of(" \t\r\n") == std::string::npos) {
                // HTML's default disclosure label when <summary> is omitted.
                summary = "\xE8\xAF\xA6\xE7\xBB\x86\xE4\xBF\xA1\xE6\x81\xAF";
            }
            float yy = y;
            LayoutSegments(ctx, summary,
                           wui::Rect{left + triW, y, std::max(40.0f, avail - triW), 4000},
                           yy, LinePitch(), S(kBodySize), theme, &links_, refs, 1u,
                           RevealAt(block.summaryBegin));
            const float used = std::max<float>(yy - y, LinePitch());
            if (group) {
                detailsHeaders_.push_back(DetailsHeader{
                    group->startLine, wui::Rect{left, y, avail, used}});
            }
            return used + RowGap();
        }
        case BlockKind::HorizontalRule: {
            const float ruleY = y + S(11.0f);
            ctx.DrawLine(wui::Point{left, ruleY}, wui::Point{left + avail, ruleY},
                         Token(wui::Token::CardBorder), 1.0f);
            return S(24.0f);
        }
        case BlockKind::Heading: {
            // Setext headings keep the underline line in their byte span; it is a
            // marker, not part of the visible title. Their title can span several
            // source lines, so drop only the trailing underline and fold the
            // remaining soft breaks into spaces.
            size_t visibleEnd = block.end;
            if (block.lineEnd > block.lineBegin + 1 &&
                block.lineEnd - 1 < state_->buffer.LineCount()) {
                visibleEnd = std::min(visibleEnd, state_->buffer.LineStart(block.lineEnd - 1));
            }
            visibleEnd = std::max(visibleEnd, block.contentStart);
            std::wstring heading = Widen(state_->buffer.Slice(
                block.contentStart, visibleEnd - block.contentStart));
            for (wchar_t& ch : heading) {
                if (ch == L'\r' || ch == L'\n') ch = L' ';
            }
            heading = StripClosingHashes(std::move(heading));
            const float size = S(HeadingFontSize(block.level));
            const float lineH = UiLineHeight(size) + S(4.0f);
            const auto lines = WrapHeading(heading, size, avail);
            // Obsidian warms its headings with a pale gold, between the ivory
            // ink and the champagne accent; other themes keep plain ink. The
            // print palette's headings use a dark gold leaning toward black.
            const wui::Color ink = theme == Theme::GoldPrint
                ? goldprint::HeadingInk
                : (ThemeIsDark(theme) ? Rgb(0xEFE2C8) : Token(wui::Token::TextPrimary));
            float ly = y + S(2.0f);
            for (const auto& line : lines) {
                ctx.DrawText(line, wui::Rect{left, ly, avail, lineH + S(2.0f)},
                             ink, size,
                             wui::WeightSemiBold, wui::TextAlign::Left, kUi);
                ly += lineH;
            }
            // VSCode / GitHub give h1 and h2 a hairline rule under a 0.3em pad.
            if (block.level <= 2) {
                const float rulePad = std::max(S(4.0f), size * 0.3f);
                const float ruleY = ly + rulePad * 0.5f;
                ctx.DrawLine(wui::Point{left, ruleY}, wui::Point{left + avail, ruleY},
                             theme == Theme::GoldPrint ? Token(wui::Token::Accent)
                                                       : Token(wui::Token::CardBorder),
                             theme == Theme::GoldPrint ? 1.2f : 1.0f);
                return ruleY - y + S(12.0f);
            }
            return ly - y + S(12.0f);
        }
        case BlockKind::Code: {
            // Fenced blocks carry an opening fence line (and usually a closing
            // one) that are markup, not content. Indented code blocks have no
            // fence lines: every line in the span is code, with up to four
            // columns of leading indentation stripped for display.
            size_t first = block.lineBegin + (block.fenced ? 1 : 0);
            size_t last = block.lineEnd;
            if (block.fenced && last > first) {
                const std::string fence = state_->buffer.Line(last - 1);
                if (fence.find("```") == 0 || fence.find("~~~") == 0) --last;
            }
            const float codeLineH = S(21.0f);
            if (block.language == "mermaid") {
                constexpr size_t kMaxMermaidSource = 1024u * 1024u;
                constexpr size_t kMaxMermaidLines = 4000u;
                std::string code;
                bool tooLarge = false;
                for (size_t i = first; i < last; ++i) {
                    if (i - first >= kMaxMermaidLines) { tooLarge = true; break; }
                    const std::string text = state_->buffer.Line(i);
                    if (code.size() + text.size() + 1 > kMaxMermaidSource) {
                        tooLarge = true;
                        break;
                    }
                    code += text;
                    code += '\n';
                }
                MermaidGraph graph = tooLarge ? MermaidGraph{} : ParseMermaid(code);
                if (graph.valid) {
                    const auto measure = [](const std::wstring& text, float fontSize) {
                        return MeasureText(text, fontSize, wui::WeightNormal, kUi);
                    };
                    LayoutMermaid(graph, avail - 16.0f, measure);
                    // Light themes derive the diagram skin from the active theme
                    // (canvas matches the code-block tint); dark themes use the
                    // Obsidian-matched skin.
                    const MermaidStyle style = ThemeIsDark(state_->theme)
                                                   ? DiagramDesignDarkStyle()
                                                   : ThemeLightMermaidStyle(
                                                         palette,
                                                         CodeBlockBackground(state_->theme));
                    const bool editing = IsVerbatimEditing(block);
                    float srcH = 0.0f;
                    if (editing) {
                        const float maxW = std::max(S(24.0f), avail - S(12.0f));
                        const auto visual = WrapVerbatimSource(block, maxW);
                        srcH = S(8.0f) + codeLineH * static_cast<float>(visual.size()) + S(8.0f);
                        ctx.FillRoundRect(
                            wui::Rect{left - S(8.0f), y, avail + S(16.0f),
                                      srcH + graph.height + S(28.0f)}, S(6.0f),
                            CodeBlockBackground(theme));
                        float ly = y + S(8.0f);
                        for (const auto& v : visual) {
                            // A rect only `avail` wide lets DWrite fold a line
                            // whose layout is slightly wider than the
                            // WrapCodeGlyphs prefix measurement, squeezing two
                            // lines into one codeLineH band and pushing the tail
                            // line up over the previous. Give it the measured
                            // width plus slack so it never wraps here.
                            const float room = std::max(
                                avail, MeasureText(v.text, S(kMonoSize), wui::WeightNormal, kMono) +
                                           S(16.0f));
                            ctx.DrawText(v.text, wui::Rect{left, ly, room, codeLineH},
                                Token(wui::Token::TextPrimary), S(kMonoSize),
                                wui::WeightNormal, wui::TextAlign::Left, kMono);
                            ly += codeLineH;
                        }
                        ctx.DrawLine(wui::Point{left, ly + S(2.0f)},
                                     wui::Point{left + avail, ly + S(2.0f)},
                                     Token(wui::Token::CardBorder), 1.0f);
                    }
                    const wui::Rect box{left - S(8.0f), y + srcH, avail + S(16.0f),
                                        graph.height + S(20.0f)};
                    PaintMermaid(ctx, graph, box, style);
                    DrawLanguageTag(ctx, block, left + avail, box.y + S(6.0f));
                    return srcH + graph.height + S(28.0f);
                }
            }
            // Wrap long lines (e.g. minified ECharts JSON) inside the code box
            // instead of letting them paint past its right edge. Every wrap
            // shares the same glyph/width measurement as the caret and selection.
            const float maxW = std::max(S(24.0f), avail - S(12.0f));
            const float firstMaxW = std::max(S(24.0f),
                maxW - CodeTopButtonsWidth(block, state_->fontScale));
            struct CodeSourceLine {
                std::wstring wide;
                std::vector<Tok> toks;
                std::vector<CodeWrapLine> wraps;
                size_t rowStart = 0;
            };
            const auto& layout = EnsureCodeLayout(block, maxW, firstMaxW, codeLineH);
            const size_t visualLines = layout.visualLines;
            const float h = codeLineH * static_cast<float>(std::max<size_t>(1, visualLines)) +
                            S(30.0f);
            if (measureOnly) return h + S(8.0f);
            constexpr size_t kMaxCodeLineBytes = 64u * 1024u;
            constexpr size_t kMaxCodeVisualLines = 20000u;
            const Lang lang = LangFromString(block.language);
            const float visFirstF = std::max(0.0f,
                (viewportTop - y - S(16.0f)) / codeLineH);
            const float visLastF = std::min(static_cast<float>(visualLines),
                (viewportBottom - y - S(16.0f)) / codeLineH);
            std::vector<CodeSourceLine> painted;
            if (visLastF > visFirstF && layout.lineCount > 0) {
                const size_t visFirst = static_cast<size_t>(visFirstF);
                const size_t visLast = std::min(visualLines,
                    static_cast<size_t>(std::ceil(visLastF)));
                const auto sourceAt = [&](size_t visual) {
                    const auto it = std::upper_bound(layout.visualBefore.begin(),
                        layout.visualBefore.begin() + layout.lineCount, visual);
                    return static_cast<size_t>(it - layout.visualBefore.begin()) - 1;
                };
                const size_t iFirst = sourceAt(visFirst);
                const size_t iLast = std::min(layout.lineCount - 1,
                    sourceAt(visLast > 0 ? visLast - 1 : 0));
                bool inComment = layout.commentBefore[iFirst] != 0;
                for (size_t i = iFirst; i <= iLast; ++i) {
                    const std::string rawLine = state_->buffer.Line(first + i);
                    const size_t prefix = block.fenced ? 0 : IndentedCodePrefix(rawLine, block.listCol);
                    const std::string line = Utf8Prefix(
                        prefix ? rawLine.substr(prefix) : rawLine, kMaxCodeLineBytes);
                    auto wraps = WrapCodeGlyphs(CodeGlyphs(line), S(kMonoSize),
                                                i == 0 ? firstMaxW : maxW);
                    if (wraps.size() > kMaxCodeVisualLines - layout.visualBefore[i]) {
                        wraps.resize(kMaxCodeVisualLines - layout.visualBefore[i]);
                    }
                    if (wraps.empty()) continue;
                    const size_t rowStart = layout.visualBefore[i];
                    const size_t rowEnd = std::min(visualLines, layout.visualBefore[i + 1]);
                    const float rowTop = y + S(16.0f) + static_cast<float>(rowStart) * codeLineH;
                    const float rowBottom = y + S(16.0f) + static_cast<float>(rowEnd) * codeLineH;
                    if (rowBottom >= viewportTop && rowTop <= viewportBottom) {
                        CodeSourceLine sl;
                        sl.wide = Widen(line);
                        sl.toks = HighlightLine(sl.wide, lang, inComment);
                        sl.wraps = std::move(wraps);
                        sl.rowStart = rowStart;
                        painted.push_back(std::move(sl));
                    } else {
                        HighlightLine(Widen(line), lang, inComment);
                    }
                }
            }
            ctx.FillRoundRect(wui::Rect{left - S(8.0f), y, avail + S(16.0f), h}, S(6.0f),
                              CodeBlockBackground(theme));
            for (const auto& sl : painted) {
                size_t row = sl.rowStart;
                for (const auto& wrap : sl.wraps) {
                    const float ly = y + S(16.0f) + static_cast<float>(row) * codeLineH;
                    ++row;
                    // The source line intersects the viewport, but a wrapped
                    // line can extend far below it; skip off-screen wraps.
                    if (ly + codeLineH < viewportTop || ly > viewportBottom) continue;
                    float x = left + S(4.0f);
                    size_t cursor = wrap.gBegin;
                    auto span = [&](size_t a, size_t z, TokKind kind) {
                        if (z <= a) return;
                        const std::wstring text = sl.wide.substr(a, z - a);
                        const float w = MeasureText(text, S(kMonoSize), wui::WeightNormal, kMono);
                        // Give DWrite the full remaining row width: a rect exactly
                        // `w` wide makes DWrite fold the last glyph onto a second
                        // line at larger font scales, producing vertical jitter.
                        const float room = std::max(w, left + avail - x);
                        ctx.DrawText(text, wui::Rect{x, ly, room, codeLineH},
                                     SyntaxColor(kind, theme), S(kMonoSize), wui::WeightNormal,
                                     wui::TextAlign::Left, kMono);
                        x += w;
                    };
                    for (const auto& t : sl.toks) {
                        if (t.start + t.len <= wrap.gBegin || t.start >= wrap.gEnd) continue;
                        const size_t a = std::max(t.start, wrap.gBegin);
                        const size_t b = std::min(t.start + t.len, wrap.gEnd);
                        span(cursor, a, TokKind::Plain);
                        span(a, b, t.kind);
                        cursor = b;
                    }
                    span(cursor, wrap.gEnd, TokKind::Plain);
                }
            }
            DrawLanguageTag(ctx, block, left + avail, y + S(4.0f));
            return h + S(8.0f);
        }
        case BlockKind::Math: {
            constexpr size_t kMaxMathSourceBytes = 64u * 1024u;
            std::wstring expr = Widen(Utf8Prefix(sourceText(), kMaxMathSourceBytes));
            const size_t close = expr.find(L"$$");
            if (close != std::wstring::npos) expr.erase(close);
            for (wchar_t& c : expr) {
                if (c == L'\n' || c == L'\r') c = L' ';
            }
            const size_t lines = std::max<size_t>(1, block.lineEnd - block.lineBegin);
            const float h = S(54.0f) + LinePitch() * static_cast<float>(lines - 1);
            if (IsVerbatimEditing(block)) {
                const float codeLineH = S(21.0f);
                const float maxW = std::max(S(24.0f), avail - S(12.0f));
                const auto visual = WrapVerbatimSource(block, maxW);
                const float srcH = S(8.0f) + codeLineH * static_cast<float>(visual.size()) +
                                  S(8.0f);
                ctx.FillRoundRect(wui::Rect{left - S(8.0f), y, avail + S(16.0f),
                                            srcH + h + S(8.0f)}, S(6.0f),
                                  CodeBlockBackground(theme));
                float ly = y + S(8.0f);
                for (const auto& v : visual) {
                    // Size the rect to the measured width plus slack so DWrite
                    // never folds a line inside the fixed codeLineH band and
                    // pushes the tail line up over the previous one.
                    const float room = std::max(
                        avail, MeasureText(v.text, S(kMonoSize), wui::WeightNormal, kMono) +
                                   S(16.0f));
                    ctx.DrawText(v.text, wui::Rect{left, ly, room, codeLineH},
                        Token(wui::Token::TextPrimary), S(kMonoSize),
                        wui::WeightNormal, wui::TextAlign::Left, kMono);
                    ly += codeLineH;
                }
                ctx.DrawLine(wui::Point{left, ly + S(2.0f)},
                             wui::Point{left + avail, ly + S(2.0f)},
                             Token(wui::Token::CardBorder), 1.0f);
                PaintMath(ctx, expr,
                          wui::Rect{left, y + srcH + S(8.0f), avail, h - S(8.0f)},
                          wui::ResolveColor(Token(wui::Token::TextPrimary), palette),
                          S(16.0f), true);
                return srcH + h + S(8.0f);
            }
            PaintMath(ctx, expr, wui::Rect{left, y, avail, h - S(8.0f)},
                      wui::ResolveColor(Token(wui::Token::TextPrimary), palette),
                      S(16.0f), true);
            return h;
        }
        case BlockKind::Table: {
            constexpr size_t kMaxTableCols = 128u;
            constexpr size_t kMaxTableCellBytes = 4096u;
            constexpr size_t kMaxTableSourceBytes = 4u * 1024u * 1024u;
            const size_t tableLen = block.end > block.start
                ? std::min(block.end - block.start, kMaxTableSourceBytes) : 0;
            const std::string tableSource = Utf8Prefix(
                state_->buffer.Slice(block.start, tableLen), kMaxTableSourceBytes);
            const TableData table = ParseTable(tableSource, kMaxTableCols);
            if (table.header.empty()) return 24.0f;
            const size_t cols = table.header.size();
            // Content-aware column widths (VSCode / GitHub `table-layout: auto`
            // style) instead of even columns. For each column measure:
            //   prefW - single-line natural width of its widest rendered cell
            //   minW  - width of its longest unbreakable token (wrapping floor)
            // This is one O(rows*cols) measurement pass plus one O(cols) water-
            // filling pass: no iteration / reflow, so it stays fast on big tables
            // while narrow columns stay narrow and long text wraps in its own column.
            const float padX = S(kTableCellPadX) * 2.0f;
            const float cellSize = S(kTableCellSize);
            // Cell wrapping lays out at cellW * 0.97f (a guard against DWrite
            // folding a run twice). Add a small slack above the natural width so
            // a column pinned to its content really fits that content on one
            // line, even for four-character CJK labels.
            const float wrapSlack = S(8.0f);
            const float minColW = std::max(S(48.0f), padX + cellSize);
            std::vector<float> prefW(cols, 0.0f), minW(cols, 0.0f);
            const size_t measureRows = table.rows.size() + 1;
            for (size_t r = 0; r < measureRows; ++r) {
                const size_t srcLine = r == 0 ? block.lineBegin
                                              : block.lineBegin + 1 + r;
                if (srcLine >= state_->buffer.LineCount()) continue;
                const std::string lineText = state_->buffer.Line(srcLine);
                const auto spans = TableCellSpans(lineText);
                const int weight = r == 0 ? wui::WeightSemiBold : wui::WeightNormal;
                for (size_t c = 0; c < cols && c < spans.size(); ++c) {
                    const std::string cellText = Utf8Prefix(lineText.substr(
                        spans[c].contentBegin,
                        spans[c].contentEnd - spans[c].contentBegin), kMaxTableCellBytes);
                    // Measure the rendered text (markup stripped), not the raw
                    // source, so `**bold**` and `[text](url)` do not inflate width.
                    std::wstring visible;
                    for (const auto& seg : ParseInline(cellText, refs)) visible += seg.text;
                    prefW[c] = std::max(prefW[c],
                        MeasureText(visible, cellSize, weight, kUi) + padX + wrapSlack);
                    // Longest unbreakable token: CJK per glyph, Latin per word.
                    for (size_t i = 0; i < visible.size();) {
                        size_t j = i + 1;
                        if (visible[i] <= 0x2E80) {
                            while (j < visible.size() && visible[j] != L' ' &&
                                   visible[j] <= 0x2E80) ++j;
                        }
                        minW[c] = std::max(minW[c],
                            MeasureText(visible.substr(i, j - i), cellSize, weight, kUi)
                                + padX + wrapSlack);
                        i = j;
                    }
                }
            }
            float sumPref = 0.0f, sumMin = 0.0f;
            for (size_t c = 0; c < cols; ++c) {
                minW[c] = std::max(minW[c], minColW);
                prefW[c] = std::max(prefW[c], minW[c]);
                sumPref += prefW[c];
                sumMin += minW[c];
            }
            std::vector<float> widths(cols);
            if (sumPref <= avail) {
                // Everything fits on one line per cell: hand out leftover space
                // in proportion to content width so the table fills the column.
                const float extra = avail - sumPref;
                for (size_t c = 0; c < cols; ++c) {
                    widths[c] = prefW[c] + extra * (prefW[c] / sumPref);
                }
            } else {
                // Content does not all fit. Pin narrow columns at their natural
                // (single-line) width so short cells like "层" or a three-character
                // label never wrap, and take the overflow only from columns whose
                // natural width exceeds the fair share. This keeps short columns
                // crisp while wide, wordy columns absorb the wrapping.
                const float fair = avail / static_cast<float>(cols);
                std::vector<int> flex;
                float pinnedSum = 0.0f;
                for (size_t c = 0; c < cols; ++c) {
                    if (prefW[c] <= fair) {
                        widths[c] = prefW[c];
                        pinnedSum += widths[c];
                    } else {
                        flex.push_back(static_cast<int>(c));
                    }
                }
                float flexMin = 0.0f, flexPref = 0.0f;
                for (int c : flex) { flexMin += minW[c]; flexPref += prefW[c]; }
                const float budget = std::max(0.0f, avail - pinnedSum);
                if (flex.empty()) {
                    for (size_t c = 0; c < cols; ++c) widths[c] *= avail / sumPref;
                } else if (flexMin <= budget) {
                    // Distribute by each flexible column's natural width so wide
                    // columns get proportionally more room, all >= minW.
                    for (int c : flex) widths[c] = prefW[c] * (budget / flexPref);
                    for (int c : flex) widths[c] = std::max(widths[c], minW[c]);
                    float got = 0.0f;
                    for (int c : flex) got += widths[c];
                    if (got > budget) {
                        for (int c : flex) widths[c] *= budget / got;
                    }
                } else {
                    for (int c : flex) widths[c] = minW[c] * (budget / flexMin);
                }
            }
            std::vector<float> colX(cols + 1);
            colX[0] = left;
            for (size_t c = 0; c < cols; ++c) colX[c + 1] = colX[c] + widths[c];

            // Lay out every cell's inline markup (code pill, bold, links, and
            // revealed raw markup when the caret sits inside a construct) into
            // styled, aligned words. The very same word list drives painting,
            // caret placement, hit-testing and selection, so they never drift.
            const float lineH = S(kTableCellLineH);
            const float cellPadY = S(kTableCellPadY);
            const size_t visualRows = table.rows.size() + 1;
            std::vector<std::vector<CellWords>> cellWords(visualRows,
                                                          std::vector<CellWords>(cols));
            std::vector<float> rowH(visualRows, S(kTableRowH));
            for (size_t r = 0; r < visualRows; ++r) {
                const size_t srcLine = r == 0 ? block.lineBegin
                                              : block.lineBegin + 1 + r;
                const std::string lineText = srcLine < state_->buffer.LineCount()
                    ? state_->buffer.Line(srcLine) : std::string{};
                const size_t lineBase = state_->buffer.LineStart(srcLine);
                const auto spans = TableCellSpans(lineText);
                const int weight = r == 0 ? wui::WeightSemiBold : wui::WeightNormal;
                for (size_t c = 0; c < cols; ++c) {
                    const float cellW = std::max(
                        0.0f, colX[c + 1] - colX[c] - S(kTableCellPadX) * 2.0f);
                    CellWords& cw = cellWords[r][c];
                    cw.cellLeft = colX[c] + S(kTableCellPadX);
                    cw.cellPadY = cellPadY;
                    cw.lineH = lineH;
                    cw.weight = weight;
                    if (c < spans.size() && spans[c].contentEnd > spans[c].contentBegin &&
                        cellW > 0.0f) {
                        const size_t cellBegin = spans[c].contentBegin;
                        const std::string cellText = Utf8Prefix(lineText.substr(
                            cellBegin, spans[c].contentEnd - cellBegin), kMaxTableCellBytes);
                        int alignInt = -1;
                        if (c < table.align.size()) alignInt = table.align[c];
                        // Wrap slightly inside the cell so DWrite never folds a
                        // word a second time inside its draw rect.
                        cw.words = LayoutCellWords(cellText, lineBase + cellBegin,
                            cellW * 0.97f, S(kTableCellSize), weight, alignInt,
                            cellW, refs, theme, RevealAt(lineBase + cellBegin));
                    }
                    int lines = 1;
                    for (const auto& w : cw.words) lines = std::max(lines, w.visual + 1);
                    rowH[r] = std::max(rowH[r],
                                       static_cast<float>(lines) * lineH + cellPadY * 2.0f);
                }
            }

            table_ = {};
            table_.block = static_cast<size_t>(&block - state_->doc.blocks.data());
            table_.cols = cols;
            table_.rows = table.rows.size();
            table_.colX = colX;
            table_.rowH = rowH;
            table_.align = table.align;
            table_.rowY.clear();
            float tableBottom = y;
            for (size_t r = 0; r < visualRows; ++r) {
                table_.rowY.push_back(tableBottom);
                tableBottom += rowH[r];
            }
            for (size_t r = 0; r < visualRows; ++r) {
                for (size_t c = 0; c < cols; ++c) {
                    cellWords[r][c].rowTop = table_.rowY[r];
                }
            }
            table_.cells = std::move(cellWords);
            table_.rect = wui::Rect{left, y, colX[cols] - left, tableBottom - y};
            // Keep this table's geometry for hit tests; only the last painted
            // table used to be reachable, so earlier ones never got the table
            // context menu or a correctly placed caret.
            tables_.push_back(table_);
            for (size_t c = 0; c <= cols; ++c) {
                ctx.DrawLine(wui::Point{colX[c], y}, wui::Point{colX[c], tableBottom},
                             Token(wui::Token::CardBorder), 1.0f);
            }
            auto rowRect = [&](size_t r) {
                return wui::Rect{left, table_.rowY[r], colX[cols] - left, rowH[r]};
            };
            // Cell-range selection (drag across cells) is painted as a translucent
            // band per selected cell plus one accent border around the whole range.
            // A character selection inside one cell is painted below as a text
            // band; painting the whole-cell range on top of it would stack two
            // translucent highlights and hide what was actually selected.
            bool selHere = !printing_ &&
                           (state_->mode == Mode::Preview || state_->mode == Mode::Split) &&
                           state_->tableSelActive && state_->tableSelBlock == table_.block &&
                           !state_->tableTextSel;
            size_t selR0 = 0, selR1 = 0, selC0 = 0, selC1 = 0;
            if (selHere) {
                selR0 = std::min(state_->tableSelRow0, state_->tableSelRow1);
                selR1 = std::max(state_->tableSelRow0, state_->tableSelRow1);
                selC0 = std::min(state_->tableSelCol0, state_->tableSelCol1);
                selC1 = std::max(state_->tableSelCol0, state_->tableSelCol1);
                selR1 = std::min(selR1, table_.rows);
                selC1 = std::min(selC1, cols - 1);
                if (selR0 > selR1 || selC0 > selC1) selHere = false;
            }
            const wui::Color selBase =
                palette.colors[static_cast<int>(wui::Token::Selection)];
            const wui::Color selFill{selBase.r, selBase.g, selBase.b, 0.34f,
                                     wui::Token::None};
            // A character selection inside one cell shares the same pale
            // Selection hue as the cell-range fill and the row hover, so at
            // plain alpha it blends into them. Nudge the hue slightly toward
            // the theme's accent and raise opacity just one notch over the
            // 0.34 cell-range wash -- enough to tell the two apart without
            // making the text band heavy or obscuring TextPrimary.
            const wui::Color selAccent =
                palette.colors[static_cast<int>(wui::Token::Accent)];
            const wui::Color textSelFill{
                selBase.r * 0.60f + selAccent.r * 0.40f,
                selBase.g * 0.60f + selAccent.g * 0.40f,
                selBase.b * 0.60f + selAccent.b * 0.40f,
                0.50f, wui::Token::None};
            // A drag inside a single cell selects characters (selAnchor..caret)
            // rather than whole cells; DrawSelectionRows skips table rows, so
            // paint that range here, over the cell background and under the text.
            const bool textSelHere = !printing_ &&
                (state_->mode == Mode::Preview ||
                                      state_->mode == Mode::Split) &&
                state_->tableTextSel && state_->tableSelActive &&
                state_->tableSelBlock == table_.block &&
                state_->selAnchor != static_cast<size_t>(-1) &&
                state_->selAnchor != state_->caret;
            const size_t textSelLo = textSelHere
                ? std::min(state_->selAnchor, state_->caret) : 0;
            const size_t textSelHi = textSelHere
                ? std::max(state_->selAnchor, state_->caret) : 0;
            ctx.FillRect(rowRect(0), theme == Theme::GoldPrint
                                         ? goldprint::TableHeaderFill
                                         : Token(wui::Token::ControlFill));
            for (size_t r = 0; r < visualRows; ++r) {
                const wui::Rect rr = rowRect(r);
                const bool header = r == 0;
                if (!header && hover_.block == table_.block && hover_.row == r) {
                    ctx.FillRect(rr, Token(wui::Token::ControlFillHover));
                }
                if (selHere && r >= selR0 && r <= selR1) {
                    const float x0 = colX[selC0];
                    const float x1 = colX[selC1 + 1];
                    ctx.FillRect(wui::Rect{x0, rr.y, x1 - x0, rr.h}, selFill);
                }
                if (!header) {
                    ctx.DrawLine(wui::Point{left, rr.Bottom()},
                                 wui::Point{colX[cols], rr.Bottom()},
                                 Token(wui::Token::CardBorder), 1.0f);
                }
                for (size_t c = 0; c < cols; ++c) {
                    // GFM applies the delimiter row's alignment to the header
                    // cells too: `---` / `:---` left, `---:` right, `:---:` centre.
                    wui::TextAlign align = wui::TextAlign::Left;
                    if (c < table.align.size()) {
                        if (table.align[c] == 0) align = wui::TextAlign::Center;
                        if (table.align[c] == 1) align = wui::TextAlign::Right;
                    }
                    const float cellW = std::max(
                        0.0f, colX[c + 1] - colX[c] - S(kTableCellPadX) * 2.0f);
                    if (cellW <= 0.0f) continue;
                    // Clip each cell so an over-long token cannot paint over the
                    // neighbouring column or row. Widen by the inline-code pill
                    // padding on both sides so its rounded ends and side padding
                    // are not sliced off by the content box (still well inside
                    // the column's own kTableCellPadX gutter).
                    const float pillClipPad = S(kTableCellSize) * 0.22f;
                    ctx.PushClip(wui::Rect{colX[c] + S(kTableCellPadX) - pillClipPad, rr.y,
                                           cellW + pillClipPad * 2.0f, rr.h});
                    const CellWords& cw = table_.cells[r][c];
                    const float cellLeft = cw.cellLeft;
                    // Selection band from the same styled word layout: handles
                    // revealed raw markup, bold/code fonts and wrapped rows.
                    if (textSelHere) {
                        for (const auto& w : cw.words) {
                            const size_t from = std::max(textSelLo, w.begin);
                            const size_t to = std::min(textSelHi, w.end);
                            if (to <= from) continue;
                            const float x0 = CellWordColumn(w, from, S(kTableCellSize), cw.weight);
                            const float x1 = CellWordColumn(w, to, S(kTableCellSize), cw.weight);
                            if (x1 <= x0) continue;
                            const float slotY = rr.y + cellPadY +
                                                lineH * static_cast<float>(w.visual);
                            ctx.FillRect(wui::Rect{cellLeft + x0, slotY - S(3.0f),
                                                   x1 - x0, lineH + S(6.0f)}, textSelFill);
                        }
                    }
                    // Coalesce adjacent words of one style on the same visual row
                    // into one draw batch (mirrors DrawSegments). Soft-break layout
                    // splits e.g. `win-default` into `win-` + `default` chunks for
                    // wrapping; painting each chunk with its own padded code pill
                    // overlapped their backgrounds on top of the previous glyphs.
                    bool inBatch = false;
                    std::wstring batchText;
                    std::string batchDest;
                    unsigned batchFlags = 0;
                    int batchVisual = 0;
                    float batchEndX = 0.0f, batchStartX0 = 0.0f;
                    size_t batchSrcEnd = 0;
                    const auto flushCellBatch = [&]() {
                        if (!inBatch || batchText.empty()) {
                            inBatch = false;
                            batchText.clear();
                            return;
                        }
                        const bool revealed = (batchFlags & jrim::kInlineRevealed) != 0;
                        const bool isLink = (batchFlags & 16) != 0;
                        const bool codeLike = ((batchFlags & 8) != 0 || revealed) &&
                                              !(revealed && isLink);
                        const int runWeight = (!revealed && (batchFlags & 1))
                            ? wui::WeightSemiBold : cw.weight;
                        const bool italic = !revealed && (batchFlags & 2) != 0;
                        const std::wstring& family =
                            ((batchFlags & 8) || revealed) ? kMono : kUi;
                        wui::Color color = codeLike ? InlineCodeColor(theme)
                                                    : Token(wui::Token::TextPrimary);
                        if (isLink) color = theme == Theme::GoldPrint ? goldprint::LinkInk
                                                                     : Token(wui::Token::Accent);
                        if (batchFlags & 32) color = ThemeIsDark(theme)
                            ? Fixed(1.0f, 0.86f, 0.35f) : Rgb(0x8A5A2B);
                        const float slotY = rr.y + cellPadY +
                                            lineH * static_cast<float>(batchVisual);
                        const float wx = cellLeft + batchStartX0;
                        const float ww = batchEndX - batchStartX0;
                        if (codeLike) {
                            const float pillPadX = S(kTableCellSize) * 0.22f;
                            const float padY = S(kTableCellSize) * 0.12f;
                            ctx.FillRoundRect(
                                wui::Rect{wx - pillPadX, slotY + padY,
                                          ww + pillPadX * 2.0f, lineH - padY * 2.0f},
                                S(kTableCellSize) * 0.20f,
                                InlineCodePillColor(theme, revealed));
                        }
                        ctx.DrawTextSingleLine(batchText,
                            wui::Rect{wx, slotY - S(3.0f), ww + 8.0f, lineH + S(6.0f)},
                            color, S(kTableCellSize), runWeight,
                            wui::TextAlign::Left, family, italic);
                        if (batchFlags & 4) {
                            ctx.DrawLine(wui::Point{wx, slotY + lineH * 0.5f},
                                         wui::Point{wx + ww, slotY + lineH * 0.5f},
                                         color, 1.0f);
                        }
                        if (isLink) {
                            const float uy = slotY + lineH * 0.84f;
                            ctx.DrawLine(wui::Point{wx, uy},
                                         wui::Point{wx + ww, uy}, color, 1.0f);
                            if (!batchDest.empty()) {
                                links_.push_back({wui::Rect{wx, slotY, ww, lineH},
                                                  batchDest, batchText});
                            }
                        }
                        inBatch = false;
                        batchText.clear();
                    };
                    for (const auto& w : cw.words) {
                        const std::wstring piece = Widen(state_->buffer.Slice(
                            w.begin, w.end - w.begin));
                        if (piece.empty()) continue;
                        const bool canMerge = inBatch && w.flags == batchFlags &&
                            w.dest == batchDest && w.visual == batchVisual &&
                            std::abs(w.x0 - batchEndX) <= 1.0f && w.begin == batchSrcEnd;
                        if (!canMerge) {
                            flushCellBatch();
                            inBatch = true;
                            batchFlags = w.flags;
                            batchDest = w.dest;
                            batchVisual = w.visual;
                            batchStartX0 = w.x0;
                        }
                        batchText += piece;
                        batchEndX = w.x1;
                        batchSrcEnd = w.end;
                    }
                    flushCellBatch();
                    ctx.PopClip();
                }
            }
            if (selHere) {
                const wui::Rect rangeRect{
                    colX[selC0], table_.rowY[selR0],
                    colX[selC1 + 1] - colX[selC0],
                    table_.rowY[selR1] + rowH[selR1] - table_.rowY[selR0]};
                ctx.StrokeRect(rangeRect, Token(wui::Token::Accent), 1.5f, 0.0f);
            }
            return table_.rect.h + S(22.0f);
        }
        case BlockKind::Quote: {
            const std::string source = sourceText();
            const int level = std::min(block.level, 4);
            const float indent = S(kQuoteIndentStep) * static_cast<float>(level);
            const float barX = left + indent;
            float yy = y;
            const float used = LayoutSegments(ctx, source,
                wui::Rect{barX + S(kQuoteTextGap), y, avail - indent - S(kQuoteTextGap), 4000},
                yy, LinePitch(), S(kBodySize), theme, &links_, refs, 0u,
                RevealAt(block.contentStart));
            // A single source line can wrap, so the rule must span every painted
            // row rather than staying at a fixed 26 DIP.
            const float barH = std::max<float>(used, S(kQuoteMinBarH));
            // Adjacent `>` lines belong to one blockquote: omit the row gap so
            // their accent bars meet edge to edge. Nested lines draw the outer
            // levels too, keeping each level's rule unbroken.
            const size_t idx = static_cast<size_t>(&block - state_->doc.blocks.data());
            const Block* next = idx + 1 < state_->doc.blocks.size()
                                    ? &state_->doc.blocks[idx + 1] : nullptr;
            const bool nextAdjacent = next && next->kind == BlockKind::Quote &&
                                      next->lineBegin == block.lineEnd;
            for (int l = 1; l <= level; ++l) {
                ctx.FillRect(wui::Rect{left + S(kQuoteIndentStep) * static_cast<float>(l), y,
                                       S(kQuoteBarW), barH},
                             Token(wui::Token::Accent));
            }
            return barH + (nextAdjacent ? 0.0f : S(kQuoteGroupGap));
        }
        case BlockKind::Bullet:
        case BlockKind::Ordered:
        case BlockKind::Task:
        case BlockKind::Paragraph:
        default: {
            const std::string source = sourceText();
            const size_t first = source.find_first_not_of(" \t\r\n");
            const size_t last = source.find_last_not_of(" \t\r\n");
            const std::string trimmed = first == std::string::npos
                ? std::string{} : source.substr(first, last - first + 1);
            if (kind == BlockKind::Paragraph) {
                // The <p align="center"> wrapper around a bare <img> carries no content.
                if (trimmed == "</p>" || trimmed == "<p>" ||
                    trimmed.rfind("<p ", 0) == 0) {
                    return 1.0f;
                }
                if (trimmed.find("<img") != std::string::npos ||
                    trimmed.rfind("![", 0) == 0) {
                    const float imageH = PaintImage(ctx, trimmed, y, avail);
                    if (imageH > 0.0f) return imageH;
                }
            }
            float xx = left;
            if (kind == BlockKind::Bullet || kind == BlockKind::Ordered ||
                kind == BlockKind::Task) {
                const float indent = 20.0f * static_cast<float>(std::min(block.level, 6));
                xx += indent;
                const wui::Color markerColor = Token(wui::Token::Accent);
                if (block.kind == BlockKind::Task) {
                    const float boxSize = S(15.0f);
                    const wui::Rect box{xx + 3.0f, y + (LinePitch() - boxSize) * 0.5f,
                                        boxSize, boxSize};
                    const size_t blockIndex =
                        static_cast<size_t>(&block - state_->doc.blocks.data());
                    const bool hot = hoverTask_ == blockIndex;
                    if (hot) ctx.FillRect(box, Token(wui::Token::ControlFillHover));
                    ctx.StrokeRect(box, markerColor, S(1.3f), 2.0f);
                    if (block.taskDone) {
                        ctx.DrawLine(wui::Point{box.x + boxSize * 0.23f,
                                                box.y + boxSize * 0.52f},
                                     wui::Point{box.x + boxSize * 0.44f,
                                                box.y + boxSize * 0.74f},
                                     markerColor, S(1.5f));
                        ctx.DrawLine(wui::Point{box.x + boxSize * 0.44f,
                                                box.y + boxSize * 0.74f},
                                     wui::Point{box.x + boxSize * 0.82f,
                                                box.y + boxSize * 0.26f},
                                     markerColor, S(1.5f));
                    }
                    // Cover the whole gutter and row height so a click anywhere
                    // near the checkbox toggles it; stop short of the task text
                    // that starts at xx+22.
                    taskBoxes_.push_back(TaskBox{block.lineBegin,
                        wui::Rect{xx - 3.0f, y, 25.0f, LinePitch()}});
                } else if (kind == BlockKind::Ordered) {
                    const std::wstring number =
                        std::to_wstring(std::max(1, block.ordinal)) + L".";
                    // Right-align in a slightly wider gutter so two- and
                    // three-digit markers stay clear of the item text at xx+22.
                    const float size = number.size() > 4 ? 10.0f : 13.0f;
                    ctx.DrawText(number, wui::Rect{xx - 8, y, 28, 22}, markerColor,
                                 size, wui::WeightSemiBold, wui::TextAlign::Right, kUi);
                } else {
                    // Typora-style bullet symbols by nesting level: disc,
                    // hollow circle, square, repeating at deeper levels.
                    static const wchar_t kBullets[] = {L'•', L'◦', L'▪'};
                    const int level = std::max(0, block.level) % 3;
                    ctx.DrawText(std::wstring(1, kBullets[level]),
                                 wui::Rect{xx, y, 22, 22}, markerColor,
                                 13.0f, wui::WeightBold, wui::TextAlign::Center, kUi);
                }
                xx += 22;
            }
            float yy = y;
            LayoutSegments(ctx, source, wui::Rect{xx, y, left + avail - xx, 4000}, yy,
                           LinePitch(), S(kBodySize), theme, &links_, refs, 0u,
                           RevealAt(block.contentStart));
            // Consecutive source lines with no blank line between them are one
            // paragraph (CommonMark soft break), parsed as separate Paragraph
            // blocks. Only add the paragraph gap after its last line: adding it
            // to every soft-break line gives them 6 DIP more space than the
            // auto-wrapped lines of the same paragraph. A blank line directly
            // below is treated as a pending soft break too, so typing on that
            // empty line does not change any row height.
            const size_t idx = static_cast<size_t>(&block - state_->doc.blocks.data());
            const bool sameParagraph = state_->ParagraphContinues(idx);
            return std::max<float>(yy - y, LinePitch()) +
                   (sameParagraph ? 0.0f : RowGap());
        }
    }
}

void PreviewWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::AppBackground));
    editRows_.clear();
    table_ = {};
    tables_.clear();
    langTags_.clear();
    copyButtons_.clear();
    taskBoxes_.clear();
    links_.clear();
    detailsHeaders_.clear();

    // Numeric labels keep their number; the definitions are collected below the
    // document, sorted by that number, so [^2] always follows [^1].
    EnsureFootnoteCache();
    InlineRefs refs;
    refs.footnotes = footnoteNumbers_;
    refs.links = state_->doc.linkDefs;

    auto editRowFor = [&](size_t row, const Block* block, float y, float height) {
        EditRow e;
        e.line = row;
        e.top = y;
        e.height = height;
        e.fontSize = S(kBodySize);
        e.weight = wui::WeightNormal;
        e.textLeft = TextLeft();
        e.contentStart = state_->buffer.LineStart(row);
        e.contentEnd = state_->buffer.LineEnd(row);
        e.kind = BlockKind::Paragraph;
        if (block) {
            e.contentStart = block->contentStart;
            e.contentEnd = block->end;
            e.kind = block->kind;
            // Blocks that belong to a list item sit at the item's text column,
            // matching PaintBlock's horizontal offset.
            e.textLeft += ListContentIndent(*block);
            if (block->kind == BlockKind::Heading && HeadingStyleValid(*state_, *block)) {
                e.fontSize = S(HeadingFontSize(block->level));
                e.weight = wui::WeightSemiBold;
            } else if (block->kind == BlockKind::Bullet ||
                       block->kind == BlockKind::Ordered ||
                       block->kind == BlockKind::Task) {
                e.textLeft += 20.0f * static_cast<float>(std::min(block->level, 6)) + 22.0f;
            } else if (block->kind == BlockKind::Quote) {
                e.textLeft += S(kQuoteIndentStep) * static_cast<float>(std::min(block->level, 4)) +
                              S(kQuoteTextGap);
            }
        } else {
            const float indent = BlankListIndent(*state_, row);
            if (indent > 0.0f) {
                e.textLeft += indent;
                const std::string line = state_->buffer.Line(row);
                e.contentStart += line.size(); // leading spaces belong to the gutter
            }
        }
        return e;
    };

    const auto visible = RenderedWindow(state_->rows, state_->previewScroll, b.h, 2);
    // PaintBlock reports the real height of a block, which can be much larger
    // than the parser's fast estimate. When the scrollbar is pinned to the
    // document end, correcting those estimates grows the total height; keep
    // the bottom pinned across frames so the last blocks come into view.
    const float totalBefore = state_->rows.Total();
    const float maxBefore = std::max(0.0f, totalBefore + S(kPreviewTopPad) - b.h);
    const bool wasAtBottom = maxBefore > 0.0f &&
        state_->previewScroll >= maxBefore - 2.0f;
    const auto topFor = [&](size_t row) {
        return b.y + S(kPreviewTopPad) - state_->previewScroll +
               state_->rows.Prefix(row);
    };
    // Highlight / selection bands must sit UNDER the glyphs; painting them
    // after the text tinted the letters and made matches hard to read. When
    // any band can appear, run a lightweight layout pass first (no text draws),
    // paint the bands, then let the paint pass below rebuild editRows_ with the
    // measured heights.
    const bool underlay = (state_->mode == Mode::Preview || state_->mode == Mode::Split) &&
        (state_->findOpen || !state_->findMarks.empty() ||
         (state_->selAnchor != static_cast<size_t>(-1) && state_->selAnchor != state_->caret));
    if (underlay) {
        size_t layoutThrough = 0;
        for (size_t row = visible.first; row < visible.last; ++row) {
            if (row < layoutThrough) continue;
            const float h = state_->rows.Get(row);
            if (h <= 0.0f) continue;
            const float y = topFor(row);
            if (y > b.Bottom()) break;
            const Block* block = state_->doc.BlockForLine(row);
            if (!block) {
                editRows_.push_back(editRowFor(row, nullptr, y, h));
                continue;
            }
            layoutThrough = std::max(layoutThrough, block->lineEnd);
            if (block->kind == BlockKind::Footnote || block->kind == BlockKind::LinkDef ||
                block->kind == BlockKind::DetailsTag || block->kind == BlockKind::Table ||
                block->kind == BlockKind::DetailsSummary) {
                continue;
            }
            if (block->kind == BlockKind::Code || block->kind == BlockKind::Math) {
                AddVerbatimEditRows(*block, y, h);
                continue;
            }
            EditRow e = editRowFor(row, block, y, h);
            const bool wrappedKinds =
                block->kind == BlockKind::Paragraph || block->kind == BlockKind::Bullet ||
                block->kind == BlockKind::Ordered || block->kind == BlockKind::Task ||
                block->kind == BlockKind::Quote;
            if (wrappedKinds) {
                const size_t end = std::min(e.contentEnd, state_->buffer.Size());
                const size_t start = std::min(e.contentStart, end);
                const float pad = TextLeft() - b.x;
                const float avail =
                    std::max(120.0f, (b.w - kScrollbarW) - pad * 2.0f);
                const std::string line = state_->buffer.Slice(start, end - start);
                e.words = LayoutWords(line, start, TextLeft() + avail - e.textLeft,
                                      e.fontSize, e.weight, &refs, state_->theme,
                                      RevealAt(start));
                e.pitch = LinePitch();
            }
            editRows_.push_back(std::move(e));
        }
        DrawSelectionRows(ctx, palette);
        editRows_.clear();
    }
    // Continuation lines of a multi-line block are normally given height 0 by the
    // parser, but an edit invalidates only the rows it touches and the parser
    // re-applies heights over the next frames. Until it catches up those lines
    // can look standalone and would be drawn a second time as raw text on top of
    // their block (a stray marker with a heading-sized caret next to it).
    // Remember where the painted block ends.
    size_t paintedThrough = 0;
    NullPaintContext nullCtx;
    for (size_t row = visible.first; row < visible.last; ++row) {
        if (row < paintedThrough) continue;
        const float h = state_->rows.Get(row);
        if (h <= 0.0f) continue;
        float y = topFor(row);
        // Rows below the fold are still measured with a null context: when a
        // large document's estimates are too small, correcting them grows the
        // total and lets the bottom-pinned scroll bring these rows into view.
        const bool onScreen = y <= b.Bottom();
        const Block* block = state_->doc.BlockForLine(row);
        // Code / math / table blocks are painted once at their first source row,
        // with all continuation rows at height 0. If streaming parse or a row
        // reset left stale non-zero heights on continuation rows, RenderedWindow
        // can land inside the block: normalise those rows and anchor y to the
        // block head, otherwise each paint would write the whole block height
        // onto a different continuation row and grow ContentHeight without end.
        if (block && row > block->lineBegin &&
            (block->kind == BlockKind::Code || block->kind == BlockKind::Math ||
             block->kind == BlockKind::Table)) {
            const size_t hi = std::min(block->lineEnd, state_->rows.Count());
            for (size_t l = block->lineBegin + 1; l < hi; ++l) {
                if (state_->rows.Get(l) != 0.0f) state_->rows.Update(l, 0.0f);
            }
            y = topFor(block->lineBegin);
        }
        if (!block) {
            if (onScreen) {
                editRows_.push_back(editRowFor(row, nullptr, y, h));
                const std::string line = state_->buffer.Line(row);
                ctx.DrawText(Widen(line), wui::Rect{TextLeft(), y, TextWidth(), h},
                             Token(wui::Token::TextPrimary), S(kBodySize), wui::WeightNormal,
                             wui::TextAlign::Left, kUi);
            }
            continue;
        }
        paintedThrough = std::max(paintedThrough, block->lineEnd);
        if (block->kind == BlockKind::Footnote || block->kind == BlockKind::LinkDef ||
            block->kind == BlockKind::DetailsTag) {
            // Footnote definitions live in the collected list at the end of the
            // document; link reference definitions and <details> markers are
            // structure only and never painted where they sit in the source.
            continue;
        }
        // Leave a few pixels above the row so large glyph ascenders are not
        // shaved by the axis-aligned clip at the top of the viewport.
        const float clipY = std::max(y - 8.0f, b.y);
        if (onScreen) {
            ctx.PushClip(wui::Rect{b.x, clipY, b.w - kScrollbarW,
                                   std::max(0.0f, b.Bottom() - clipY)});
        }
        const float measured = PaintBlock(onScreen ? static_cast<wui::PaintCtx&>(ctx)
                                                   : static_cast<wui::PaintCtx&>(nullCtx),
                                          palette, *block, y, b.w - kScrollbarW,
                                          &refs, b.y, b.Bottom(), !onScreen);
        if (onScreen) ctx.PopClip();
        const float rowHeight = measured > 0.0f ? measured : h;
        if (onScreen && block->kind == BlockKind::Table) {
            AddTableEditRows(*block, y, rowHeight);
        } else if (onScreen && (block->kind == BlockKind::Code ||
                                block->kind == BlockKind::Math)) {
            // Code (incl. Mermaid) and formulas paint many source lines as one
            // block; map each line separately so it can be clicked and edited.
            AddVerbatimEditRows(*block, y, rowHeight);
        } else if (onScreen && block->kind != BlockKind::DetailsSummary) {
            EditRow e = editRowFor(row, block, y, rowHeight);
            // Record the painted word boxes, so hit-testing and the selection
            // highlight work per visual row. The width has to be the one PaintBlock
            // lays out with (it trims the column by the same side padding twice);
            // using the full viewport width here predicted fewer rows than were
            // painted, which left the last wrapped row without a highlight.
            const bool wrappedKinds =
                block->kind == BlockKind::Paragraph || block->kind == BlockKind::Bullet ||
                block->kind == BlockKind::Ordered || block->kind == BlockKind::Task ||
                block->kind == BlockKind::Quote;
            if (wrappedKinds) {
                const size_t end = std::min(e.contentEnd, state_->buffer.Size());
                const size_t start = std::min(e.contentStart, end);
                const float pad = TextLeft() - b.x;
                const float avail =
                    std::max(120.0f, (b.w - kScrollbarW) - pad * 2.0f);
                const std::string line = state_->buffer.Slice(start, end - start);
                e.words = LayoutWords(line, start, TextLeft() + avail - e.textLeft,
                                      e.fontSize, e.weight, &refs, state_->theme,
                                      RevealAt(start));
                e.pitch = LinePitch(); // the text layout's fixed row pitch
            }
            editRows_.push_back(std::move(e));
        }
        if (measured > 0 && block->lineBegin < state_->rows.Count() &&
            std::abs(measured - state_->rows.Get(block->lineBegin)) > 1.0f) {
            state_->rows.Update(block->lineBegin, measured);
            const size_t hi = std::min(block->lineEnd, state_->rows.Count());
            for (size_t l = block->lineBegin + 1; l < hi; ++l) {
                if (state_->rows.Get(l) != 0.0f) state_->rows.Update(l, 0.0f);
            }
        }
    }
    // If we were pinned to the document end, keep the bottom pinned as measured
    // heights replace the parser's estimates. One extra pass lays out the rows
    // that just came into view; the loop converges once their heights are final.
    if (wasAtBottom && bottomPasses_ < 8 &&
        state_->rows.Total() > totalBefore + 0.5f) {
        state_->previewScroll =
            std::max(0.0f, state_->rows.Total() + S(kPreviewTopPad) - b.h);
        ++bottomPasses_;
        Invalidate(wui::AffectsRender);
    }

    // Collected footnote list: below the last document row, ordered by the
    // number each reference prints. Definitions are not drawn at their source.
    if (!footnoteEntries_.empty()) {
        const float listTop = b.y + S(kPreviewTopPad) + state_->rows.Total()
                              - state_->previewScroll;
        const float listH = FootnoteListHeight();
        if (listTop < b.Bottom() && listTop + listH > b.y) {
            const float clipY = std::max(listTop - 8.0f, b.y);
            ctx.PushClip(wui::Rect{b.x, clipY, b.w - kScrollbarW,
                                   std::max(0.0f, b.Bottom() - clipY)});
            PaintFootnoteList(ctx, palette, listTop, &refs);
            ctx.PopClip();
        }
    }

    if ((state_->mode == Mode::Preview || state_->mode == Mode::Split) && Focused()) {
        SyncCaretView();
        float cx = caretX_;
        if (!composition_.empty()) {
            float compSize = S(kBodySize);
            int compWeight = wui::WeightNormal;
            CompositionFont(compSize, compWeight);
            const float compW = MeasureText(composition_, compSize, compWeight, kUi);
            // Single-line draw with slack: giving DWrite the exact measured width
            // lets its layout come out a hair wider and break at punctuation
            // ("we'r" wraps to "we'" / "r"), which painted the tail on a second
            // row and stretched the caret across both.
            ctx.DrawTextSingleLine(composition_, wui::Rect{cx, caretY_, compW + 8.0f, caretH_},
                                   Token(wui::Token::TextPrimary), compSize, compWeight,
                                   wui::TextAlign::Left, kUi);
            ctx.DrawLine(wui::Point{cx, caretY_ + caretH_},
                         wui::Point{cx + compW, caretY_ + caretH_},
                         Token(wui::Token::Accent), 1.0f);
            cx += compW;
        }
        ctx.FillRect(wui::Rect{cx, caretY_, 1.5f, caretH_}, Token(wui::Token::Accent));
    }
    PaintScrollbar(ctx, b, state_->previewScroll, ContentHeight(), scrolling_);
    // An outline jump can only estimate where the target sits: blocks below the
    // viewport still carry the parser's guess, not the height this paint just
    // measured. Re-aim after each pass until the offset stops moving (the index
    // converges once those blocks have been laid out once), with a hard cap so a
    // target pinned at the document end cannot repaint forever.
    if (revealLine_ != static_cast<size_t>(-1) && revealPasses_ < 8) {
        const float top = state_->rows.Prefix(revealLine_);
        const float max = std::max(0.0f, ContentHeight() - b.h);
        const float want = std::clamp(top - 8.0f, 0.0f, max);
        if (std::abs(want - state_->previewScroll) > 1.0f) {
            state_->previewScroll = want;
            ++revealPasses_;
            Invalidate(wui::AffectsRender);
        } else {
            revealLine_ = static_cast<size_t>(-1);
        }
    }
}

// ===========================================================================
// PDF 导出/打印：块高测量（空上下文）与按区间绘制
// ===========================================================================
namespace {

struct PrintingGuard {
    bool& flag;
    explicit PrintingGuard(bool& f) : flag(f) { flag = true; }
    ~PrintingGuard() { flag = false; }
};

} // namespace

void PreviewWidget::PaintFootnoteList(wui::PaintCtx& ctx, const wui::ThemePalette& palette,
                                      float listTop, const InlineRefs* refs) {
    (void)palette;
    ctx.DrawLine(wui::Point{TextLeft(), listTop + 11},
                 wui::Point{TextLeft() + TextWidth(), listTop + 11},
                 Token(wui::Token::CardBorder), 1.0f);
    ctx.DrawText(L"脚注", wui::Rect{TextLeft(), listTop + 16, TextWidth(), 20},
                 Token(wui::Token::TextSecondary), 11.0f, wui::WeightSemiBold,
                 wui::TextAlign::Left, kUi);
    const Theme theme = state_->theme;
    for (size_t i = 0; i < footnoteEntries_.size(); ++i) {
        const FootnoteEntry& entry = footnoteEntries_[i];
        if (entry.block >= state_->doc.blocks.size()) continue;
        const Block& blk = state_->doc.blocks[entry.block];
        const size_t from = std::min(blk.contentStart, state_->buffer.Size());
        const size_t to = std::min(blk.end, state_->buffer.Size());
        const std::string src = to > from ? state_->buffer.Slice(from, to - from)
                                          : std::string{};
        const float rowTop = listTop + 40.0f + 30.0f * static_cast<float>(i);
        const std::wstring mark = L"[" + std::to_wstring(entry.number) + L"] ";
        const float markW = MeasureText(mark, 11.0f, wui::WeightSemiBold, kUi) + 4.0f;
        ctx.DrawText(mark, wui::Rect{TextLeft(), rowTop + 3, markW, 20},
                     Token(wui::Token::Accent), 11.0f, wui::WeightSemiBold,
                     wui::TextAlign::Left, kUi);
        float yy = rowTop;
        LayoutSegments(ctx, src,
            wui::Rect{TextLeft() + markW, rowTop, TextWidth() - markW, 4000},
            yy, 22.0f, S(kBodySize) - 1.0f, theme, &links_, refs);
        if (printing_) continue; // 纸面不需要命中测试行
        EditRow e;
        e.line = blk.lineBegin;
        e.top = rowTop;
        e.height = 30.0f;
        e.fontSize = S(kBodySize) - 1.0f;
        e.weight = wui::WeightNormal;
        e.textLeft = TextLeft();
        e.contentStart = blk.contentStart;
        e.contentEnd = blk.end;
        e.kind = BlockKind::Footnote;
        editRows_.push_back(std::move(e));
    }
}

std::vector<PreviewWidget::PrintSpan> PreviewWidget::MeasurePrintSpans(
    const wui::ThemePalette& palette) {
    PrintingGuard guard(printing_);
    printUnits_.clear();
    printMeta_.clear();
    links_.clear();
    tables_.clear();
    NullPaintContext nullCtx;
    EnsureFootnoteCache();
    InlineRefs refs;
    refs.footnotes = footnoteNumbers_;
    refs.links = state_->doc.linkDefs;
    // Same width argument as PaintPrintSlice so measurement and paint never diverge.
    const float width = Bounds().w - kScrollbarW;
    float y = 0.0f;
    for (size_t i = 0; i < state_->doc.blocks.size(); ++i) {
        const Block& b = state_->doc.blocks[i];
        if (b.kind == BlockKind::Footnote || b.kind == BlockKind::LinkDef ||
            b.kind == BlockKind::DetailsTag) {
            continue;
        }
        const float h = PaintBlock(nullCtx, palette, b, y, width, &refs,
                                   -1.0e30f, 1.0e30f, true);
        if (h <= 0.0f) continue; // 空 <p> 包装等零高度结构不占纸面空间
        printUnits_.push_back(PrintUnit{i, y, y + h});
        PrintMeta meta;
        meta.keepWithNext = (b.kind == BlockKind::Heading && HeadingStyleValid(*state_, b));
        std::string lang = b.language;
        for (char& c : lang) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (b.kind == BlockKind::Code && lang != "mermaid") {
            meta.lineOffset = S(16.0f);   // 与 PaintBlock Code 分支首行 ly 偏移一致
            meta.linePitch = S(21.0f);    // 与 PaintBlock Code 分支 codeLineH 一致
        }
        printMeta_.push_back(meta);
        y += h;
    }
    if (!footnoteEntries_.empty()) {
        const float h = FootnoteListHeight();
        printUnits_.push_back(PrintUnit{static_cast<size_t>(-1), y, y + h});
        printMeta_.push_back(PrintMeta{});
        y += h;
    }
    std::vector<PrintSpan> spans;
    spans.reserve(printUnits_.size());
    for (size_t i = 0; i < printUnits_.size(); ++i) {
        PrintSpan s;
        s.top = printUnits_[i].top;
        s.bottom = printUnits_[i].bottom;
        if (i < printMeta_.size()) {
            s.keepWithNext = printMeta_[i].keepWithNext;
            s.lineOffset = printMeta_[i].lineOffset;
            s.linePitch = printMeta_[i].linePitch;
        }
        spans.push_back(s);
    }
    return spans;
}

void PreviewWidget::PaintPrintSlice(wui::PaintCtx& ctx, const wui::ThemePalette& palette,
                                    float sliceTop, float sliceBottom, float drawOffsetY) {
    PrintingGuard guard(printing_);
    EnsureFootnoteCache();
    InlineRefs refs;
    refs.footnotes = footnoteNumbers_;
    refs.links = state_->doc.linkDefs;
    const float width = Bounds().w - kScrollbarW;
    links_.clear();
    for (const auto& u : printUnits_) {
        if (u.bottom <= sliceTop + 0.01f || u.top >= sliceBottom - 0.01f) continue;
        const float y = u.top - sliceTop + drawOffsetY;
        if (u.blockIndex != static_cast<size_t>(-1)) {
            if (u.blockIndex >= state_->doc.blocks.size()) continue;
            // Page-visible span within this block, in PaintBlock coordinates.
            const float visibleTop = drawOffsetY;
            const float visibleBottom = drawOffsetY + (sliceBottom - sliceTop);
            PaintBlock(ctx, palette, state_->doc.blocks[u.blockIndex], y, width, &refs,
                       visibleTop, visibleBottom, false);
        } else {
            PaintFootnoteList(ctx, palette, y, &refs);
        }
    }
}

void PreviewWidget::PaintPrintColophon(wui::PaintCtx& ctx, float rightEdge, float centerY) {
    if (!printIconTried_) {
        printIconTried_ = true;
        printIcon_ = LoadEmbeddedBitmap(kTitleIconResource);
    }

    // 双行字组：第一行 Jmark 略大、SemiBold、暗金偏黑；第二行 tagline 小一号、暖灰。
    // 两行紧排成出版署名牌，配深墨金底圆角章反衬浅香槟色骏马标，克制而精致。
    constexpr float kBadge = 24.0f;
    constexpr float kGap = 9.0f;
    const float w1 = MeasureText(L"Jmark", 11.5f, wui::WeightSemiBold, kUi);
    const float w2 = MeasureText(L"markdown editor print", 9.0f, wui::WeightNormal, kUi);
    const float textW = std::max(w1, w2) + 3.0f;
    const float groupW = kBadge + kGap + textW;

    const wui::Rect badge{rightEdge - groupW, centerY - kBadge * 0.5f, kBadge, kBadge};
    const wui::Rect inner{badge.x + 2.2f, badge.y + 2.2f, kBadge - 4.4f, kBadge - 4.4f};

    ctx.FillRoundRect(badge, 5.5f, goldprint::HeadingInk);
    if (printIcon_ && printIcon_->Valid()) {
        ctx.DrawBitmap(printIcon_.get(), inner);
    } else {
        // 无内嵌资源（如无头测试二进制）时的回退：底章上直接压白色 J 字母
        ctx.DrawText(L"J", badge, Token(wui::Token::TextOnAccent), 13.0f, wui::WeightBold,
                     wui::TextAlign::Center, kUi);
    }

    const float tx = badge.x + kBadge + kGap;
    ctx.DrawText(L"Jmark", wui::Rect{tx, centerY - 12.5f, textW, 13.5f},
                 goldprint::HeadingInk, 11.5f, wui::WeightSemiBold, wui::TextAlign::Left, kUi);
    ctx.DrawText(L"markdown editor print", wui::Rect{tx, centerY + 1.0f, textW, 12.0f},
                 Token(wui::Token::TextSecondary), 9.0f, wui::WeightNormal,
                 wui::TextAlign::Left, kUi);
}

// ===========================================================================
// SplitterWidget / StatusBarWidget / RootWidget
// ===========================================================================
SplitterWidget::SplitterWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

void SplitterWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::CardBackground));
    const float cx = b.x + b.w * 0.5f;
    ctx.DrawLine(wui::Point{cx, b.y + 8}, wui::Point{cx, b.Bottom() - 8},
                 Token(wui::Token::CardBorder), 1.0f);
    for (int i = -1; i <= 1; ++i) {
        ctx.FillEllipse(wui::Rect{cx - 2, b.y + b.h * 0.5f + i * 6 - 2, 4, 4},
                        Token(wui::Token::TextDisabled));
    }
}

void SplitterWidget::OnPointerDown(const wui::Point& p) { (void)p; dragging_ = true; }
void SplitterWidget::OnPointerMove(const wui::Point& p) {
    if (!dragging_) return;
    const wui::Rect parent = Parent() ? Parent()->Bounds() : Bounds();
    state_->splitRatio = std::clamp((p.x - parent.x) / std::max(1.0f, parent.w), 0.2f, 0.8f);
    Invalidate(wui::AffectsMeasure | wui::AffectsRender);
}
void SplitterWidget::OnPointerUp(const wui::Point& p) { (void)p; dragging_ = false; }

StatusBarWidget::StatusBarWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

int StatusBarWidget::Hit(float x, float y) const {
    const wui::Rect b = Bounds();
    if (ModeChipRect().Contains(wui::Point{x, y})) return 16;
    x -= b.x;
    y -= b.y;
    if (y < 0 || y > b.h) return 0;
    if (x >= kMenuToggleX && x < kMenuToggleX + kMenuToggleW) return 14;
    if (x >= kLogoX && x < kLogoX + 24.0f && y >= kLogoY && y < kLogoY + 24.0f) return 15;
    if (!state_->menuExpanded) return 0;
    const float menus[] = {kMenuStart, kMenuStart + kMenuStep,
                           kMenuStart + kMenuStep * 2.0f, kMenuStart + kMenuStep * 3.0f};
    for (int i = 0; i < 4; ++i) {
        if (x >= menus[i] && x < menus[i] + kMenuWidth) return 10 + i;
    }
    return 0;
}

void StatusBarWidget::OnPointerDown(const wui::Point& p) {
    pressed_ = Hit(p.x, p.y);
    if (pressed_ == 16) {
        // The bottom-left 源码/预览 chip cycles three metrics states:
        // collapsed -> characters + frame timings -> characters only.
        state_->statusMetricsLevel = (state_->statusMetricsLevel + 1) % 3;
        statusText_.clear();
        statusTextWidth_ = 0.0f;
        pressed_ = 0;
        if (OnStatusToggle) OnStatusToggle();
        Invalidate(wui::AffectsRender);
        return;
    }
    if (pressed_ == 14) {
        state_->menuExpanded = !state_->menuExpanded;
        // Folding only flips the chevron; the mark has its own toy.
        toggleAnim_ = 0.0f;
        if (OnMenuToggle) OnMenuToggle();
        pressed_ = 0;
        Invalidate(wui::AffectsRender);
        return;
    }
    if (pressed_ == 15) {
        // Clicking the mark gives it a spin of a few turns that runs itself down,
        // alternating direction so repeated clicks never feel canned.
        logoAnim_ = 0.0f;
        logoDir_ = -logoDir_;
        pressed_ = 0;
        Invalidate(wui::AffectsRender);
        return;
    }
    if (pressed_ >= 10 && pressed_ <= 13 && OnMenu) {
        const float menus[] = {kMenuStart, kMenuStart + kMenuStep,
                               kMenuStart + kMenuStep * 2.0f, kMenuStart + kMenuStep * 3.0f};
        OnMenu(pressed_ - 10, wui::Point{Bounds().x + menus[pressed_ - 10], Bounds().y});
        pressed_ = 0;
    }
}

void StatusBarWidget::OnPointerUp(const wui::Point& p) { (void)p; pressed_ = 0; }

void StatusBarWidget::OnPointerMove(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (hit != hover_) { hover_ = hit; Invalidate(wui::AffectsRender); }
}

bool StatusBarWidget::AdvanceAnimations(float dt) {
    constexpr float kToggleSeconds = 0.26f;
    constexpr float kLogoSeconds = 1.4f;
    bool busy = false;
    if (toggleAnim_ < 1.0f) {
        toggleAnim_ = std::min(1.0f, toggleAnim_ + dt / kToggleSeconds);
        busy = true;
    }
    if (logoAnim_ < 1.0f) {
        logoAnim_ = std::min(1.0f, logoAnim_ + dt / kLogoSeconds);
        busy = true;
    }
    return busy;
}

wui::Rect StatusBarWidget::ModeChipRect() const {
    const wui::Rect b = Bounds();
    return wui::Rect{b.Right() - kChipW - kChipGap,
                     b.y + (b.h - 22.0f) * 0.5f, kChipW, 22.0f};
}

void StatusBarWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::CardBackground));
    ctx.DrawLine(wui::Point{b.x, b.y}, wui::Point{b.Right(), b.y},
                 Token(wui::Token::CardBorder), 1.0f);

    if (!iconTried_) {
        iconTried_ = true;
        icon_ = LoadEmbeddedBitmap(kTitleIconResource);
    }
    const wui::Rect logo{b.x + kLogoX, b.y + kLogoY, 24, 24};
    // Clicking the mark sets it spinning three turns; a quartic ease-out bleeds
    // the speed off over the whole run, so it settles instead of stopping dead.
    const float logoEase = logoAnim_ < 1.0f
        ? 1.0f - std::pow(1.0f - logoAnim_, 4.0f) : 1.0f;
    if (logoEase < 1.0f) {
        wui::PaintTransform t;
        t.pivot = wui::Point{logo.x + logo.w * 0.5f, logo.y + logo.h * 0.5f};
        t.rotation = logoDir_ * 1080.0f * (1.0f - logoEase);
        ctx.PushTransform(t);
    }
    if (icon_ && icon_->Valid()) {
        ctx.DrawBitmap(icon_.get(), logo);
    } else {
        ctx.FillRoundRect(logo, 5.0f, Token(wui::Token::Accent));
        ctx.DrawText(L"J", logo, Token(wui::Token::TextOnAccent),
                     14.0f, wui::WeightBold, wui::TextAlign::Center, kUi);
    }
    if (logoEase < 1.0f) ctx.PopTransform();
    ctx.DrawText(L"Jmark", wui::Rect{b.x + 40, b.y, 76, b.h},
                 Token(wui::Token::TextPrimary), 12.5f, wui::WeightSemiBold,
                 wui::TextAlign::Left, kUi);

    const wui::Rect toggle{b.x + kMenuToggleX, b.y + 10, kMenuToggleW, 22};
    const bool toggleHot = hover_ == 14 || pressed_ == 14;
    if (toggleHot) ctx.FillRoundRect(toggle, 5.0f, Token(wui::Token::ControlFillHover));
    // A 180-degree spin maps the "greater than" chevron onto the "less than" one,
    // so the flip itself carries the state change; the plate stays put.
    const float spin = toggleAnim_ < 1.0f
        ? 1.0f - std::pow(1.0f - toggleAnim_, 3.0f) : 1.0f;
    if (spin < 1.0f) {
        wui::PaintTransform t;
        t.pivot = wui::Point{toggle.x + toggle.w * 0.5f, toggle.y + toggle.h * 0.5f};
        t.scaleX = 0.82f + 0.18f * spin;
        t.scaleY = 0.82f + 0.18f * spin;
        t.rotation = -180.0f * (1.0f - spin);
        ctx.PushTransform(t);
    }
    // Two stroked arms rather than a "‹" glyph: a glyph's ink sits on one side of
    // its baseline, which reads as off-centre inside the plate. Lines centre
    // exactly at the plate's midpoint and rotate around the same point.
    const float cx = toggle.x + toggle.w * 0.5f;
    const float cy = toggle.y + toggle.h * 0.5f;
    const float dir = state_->menuExpanded ? -1.0f : 1.0f;
    const wui::Color ink =
        Token(toggleHot ? wui::Token::TextPrimary : wui::Token::TextSecondary);
    ctx.DrawLine(wui::Point{cx - dir * 2.2f, cy - 4.4f}, wui::Point{cx + dir * 3.2f, cy},
                 ink, 1.6f);
    ctx.DrawLine(wui::Point{cx + dir * 3.2f, cy}, wui::Point{cx - dir * 2.2f, cy + 4.4f},
                 ink, 1.6f);
    if (spin < 1.0f) ctx.PopTransform();

    if (state_->menuExpanded) {
        const wchar_t* labels[] = {L"文件", L"编辑", L"视图", L"帮助"};
        const float menus[] = {kMenuStart, kMenuStart + kMenuStep,
                               kMenuStart + kMenuStep * 2.0f, kMenuStart + kMenuStep * 3.0f};
        for (int i = 0; i < 4; ++i) {
            const bool active = hover_ == 10 + i || pressed_ == 10 + i;
            if (active) {
                ctx.FillRoundRect(wui::Rect{b.x + menus[i] - 2, b.y + 6,
                                            kMenuWidth + 2.0f, 29}, 5.0f,
                                  Token(wui::Token::ControlFillHover));
            }
            ctx.DrawText(labels[i], wui::Rect{b.x + menus[i], b.y, kMenuWidth, b.h},
                         Token(wui::Token::TextPrimary), 12.5f, wui::WeightNormal,
                         wui::TextAlign::Center, kUi);
        }
    }

    const size_t line = state_->buffer.LineOf(state_->caret) + 1;
    // The column counts characters, not UTF-8 bytes, so a CJK line does not
    // report column 63 for its 21st character.
    const size_t lineStart = state_->buffer.LineStart(line - 1);
    size_t col = 1;
    for (size_t p = lineStart; p < state_->caret; ) {
        const size_t next = state_->buffer.NextCodePoint(p);
        if (next <= p) break;
        p = next;
        ++col;
    }
    const size_t chars = state_->buffer.CharCount();
    const wchar_t* mode = state_->mode == Mode::Source ? L"源码" :
                          (state_->mode == Mode::Split ? L"分栏" : L"预览");
    const float statusX = state_->menuExpanded
        ? kMenuStart + kMenuStep * 4.0f - 4.0f
        : kMenuStart;
    // Leave room for the chip pinned at the far right of the strip.
    const float statusW = std::max(0.0f, b.w - statusX - kChipW - kChipGap * 2.0f);
    const int level = std::clamp(state_->statusMetricsLevel, 0, 2);
    const auto now = std::chrono::steady_clock::now();
    const bool metricsChanged = statusWidth_ != statusW || statusLine_ != line ||
        statusCol_ != col || statusChars_ != chars || statusMode_ != state_->mode ||
        statusMenu_ != state_->menuExpanded || statusLevel_ != level;
    if (metricsChanged || statusText_.empty() ||
        now - statusTextAt_ >= std::chrono::milliseconds(100)) {
        std::wstring right;
        if (level != AppState::kStatusMetricsCollapsed) {
            // Every number occupies a fixed-width slot (figure spaces, never
            // leading zeros), so counting one more character cannot change the
            // strip width or shift the fixed mode chip.
            right = L"行 " + FixedSlot(static_cast<long long>(line), 4) +
                L", 列 " + FixedSlot(static_cast<long long>(col), 4) + L"    " +
                FixedSlot(static_cast<long long>(chars), 6) + L" 字符";
            if (level == AppState::kStatusMetricsFull) {
                right += L"    " +
                    FixedSlot(static_cast<long long>(state_->parsedBlocks), 4) + L" 块    首屏 " +
                    FixedSlot(static_cast<long long>(state_->firstFrameMs), 4) + L" ms    解析 " +
                    FixedSlot(static_cast<long long>(state_->parseMs), 4) + L" ms    帧 " +
                    FixedSlot(static_cast<long long>(state_->frameMs), 4) + L" ms";
            }
        }
        // The status strip is a single line: when the window is narrow the tail
        // is ellipsised instead of wrapping onto a second row.
        if (MeasureText(right, 11.5f, wui::WeightNormal, kUi) > statusW) {
            while (!right.empty() &&
                   MeasureText(right + L"…", 11.5f, wui::WeightNormal, kUi) > statusW) {
                right.pop_back();
            }
            right += L"…";
        }
        statusText_ = std::move(right);
        statusTextWidth_ = MeasureText(statusText_, 11.5f, wui::WeightNormal, kUi);
        statusWidth_ = statusW;
        statusLine_ = line;
        statusCol_ = col;
        statusChars_ = chars;
        statusMode_ = state_->mode;
        statusMenu_ = state_->menuExpanded;
        statusLevel_ = level;
        statusTextAt_ = now;
    }
    // Fixed bottom-left chip: shows the current 源码/分栏/预览 mode and cycles
    // the right-hand metrics through collapsed / full / chars-only on click.
    const wui::Rect chip = ModeChipRect();
    const bool chipHot = hover_ == 16 || pressed_ == 16;
    ctx.FillRoundRect(chip, 4.0f,
                      Token(chipHot ? wui::Token::ControlFill
                                    : wui::Token::ControlFillHover));
    // Status chrome keeps a fixed 11.5 DIP font; Ctrl + wheel zoom scales the
    // document only, never this button.
    ctx.DrawText(mode, chip, Token(wui::Token::TextPrimary), 11.5f,
                 wui::WeightNormal, wui::TextAlign::Center, kUi);
    if (statusW > 0.0f) {
        ctx.DrawText(statusText_, wui::Rect{b.x + statusX, b.y, statusW, b.h},
                     Token(wui::Token::TextSecondary), 11.5f, wui::WeightNormal,
                     wui::TextAlign::Right, kUi);
    }
}

// ===========================================================================
// FindBarWidget
// ===========================================================================
FindBarWidget::FindBarWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

void FindBarWidget::CommitSearch() {
    state_->RefreshFindMatches();
    state_->findHit = 0;
    if (state_->FindNext(true) && OnRevealLine) {
        OnRevealLine(state_->buffer.LineOf(state_->findPos));
    }
    Invalidate(wui::AffectsRender);
}

void FindBarWidget::SearchNext(bool forward) {
    if (state_->FindNext(forward) && OnRevealLine) {
        OnRevealLine(state_->buffer.LineOf(state_->findPos));
    }
    Invalidate(wui::AffectsRender);
}

std::wstring& FindBarWidget::ActiveText() {
    return ActiveField() == Field::Replace ? state_->replaceText : state_->findText;
}

void FindBarWidget::SyncFieldState() const {
    const Field active = ActiveField();
    if (active != lastField_ || state_->findTab != lastTab_) {
        lastField_ = active;
        lastTab_ = state_->findTab;
        const size_t n = (active == Field::Replace ? state_->replaceText
                                                   : state_->findText).size();
        caretPos_ = n;
        selAnchor_ = n;
    }
    const size_t n = (active == Field::Replace ? state_->replaceText
                                               : state_->findText).size();
    caretPos_ = std::min(caretPos_, n);
    selAnchor_ = std::min(selAnchor_, n);
}

size_t FindBarWidget::IndexAtX(Field which, const std::wstring& text, float x) const {
    const wui::Rect field = FieldRect(which);
    float cx = field.x + TextInset(which);
    if (x <= cx) return 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const float w = FindFieldCharWidth(text[i]);
        if (x < cx + w * 0.5f) return i;
        cx += w;
    }
    return text.size();
}

void FindBarWidget::EraseSelection() {
    SyncFieldState();
    std::wstring& text = ActiveText();
    const size_t lo = std::min(caretPos_, selAnchor_);
    const size_t hi = std::max(caretPos_, selAnchor_);
    if (hi > lo) {
        text.erase(lo, hi - lo);
        caretPos_ = selAnchor_ = lo;
    }
}

void FindBarWidget::InsertAtCaret(const std::wstring& insert) {
    SyncFieldState();
    std::wstring& text = ActiveText();
    const size_t lo = std::min(caretPos_, selAnchor_);
    const size_t hi = std::max(caretPos_, selAnchor_);
    text.replace(lo, hi - lo, insert);
    caretPos_ = selAnchor_ = lo + insert.size();
}

float FindBarWidget::CounterReserve() const {
    return state_->findText.empty() ? 10.0f : 70.0f;
}

wui::Rect FindBarWidget::ButtonRect(Button button) const {
    const wui::Rect b = Bounds();
    const float r0 = b.y + 6.0f;
    const float r1 = b.y + 40.0f;
    const wui::Rect close{b.Right() - 36.0f, r0 + 1.0f, 26.0f, 26.0f};
    const wui::Rect next{close.x - 30.0f, r0 + 1.0f, 26.0f, 26.0f};
    const wui::Rect prev{next.x - 30.0f, r0 + 1.0f, 26.0f, 26.0f};
    const wui::Rect regex{prev.x - 30.0f, r0 + 1.0f, 26.0f, 26.0f};
    switch (button) {
        case Button::Close:         return close;
        case Button::Next:          return next;
        case Button::Prev:          return prev;
        case Button::Regex:         return regex;
        case Button::ToggleReplace: return {b.x + 6.0f, r0 + 2.0f, 24.0f, 24.0f};
        case Button::ReplaceAll:    return {b.Right() - 86.0f, r1, 76.0f, 28.0f};
        case Button::ReplaceOne:    return {b.Right() - 148.0f, r1, 56.0f, 28.0f};
        default:                    return {};
    }
}

wui::Rect FindBarWidget::FieldRect(Field field) const {
    const wui::Rect b = Bounds();
    if (field == Field::Replace) {
        const float left = b.x + 34.0f;
        const float right = ButtonRect(Button::ReplaceOne).x - 6.0f;
        return {left, b.y + 40.0f, std::max(40.0f, right - left), 28.0f};
    }
    const float left = b.x + 34.0f;
    const float right = ButtonRect(Button::Regex).x - 8.0f;
    return {left, b.y + 6.0f, std::max(40.0f, right - left), 28.0f};
}

FindBarWidget::Button FindBarWidget::Hit(const wui::Point& p) const {
    static const Button kRowButtons[] = {
        Button::ToggleReplace, Button::Regex, Button::Prev, Button::Next,
        Button::Close};
    for (Button b : kRowButtons) {
        if (ButtonRect(b).Contains(p)) return b;
    }
    if (state_->findTab == 1) {
        if (ButtonRect(Button::ReplaceOne).Contains(p)) return Button::ReplaceOne;
        if (ButtonRect(Button::ReplaceAll).Contains(p)) return Button::ReplaceAll;
    }
    return Button::None;
}

void FindBarWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    SyncFieldState();
    // The card background is the exact size of the floating card even if an
    // outer container hands us a taller rect.
    const wui::Rect b{Bounds().x, Bounds().y, Bounds().w, CardHeight()};
    // Soft layered shadow so the card lifts cleanly off light or dark content.
    ctx.FillRoundRect(wui::Rect{b.x + 1.0f, b.y + 3.0f, b.w, b.h}, 9.0f,
                      wui::Color{0.0f, 0.0f, 0.0f, 0.06f, wui::Token::None});
    ctx.FillRoundRect(wui::Rect{b.x, b.y + 1.5f, b.w, b.h}, 8.0f,
                      wui::Color{0.0f, 0.0f, 0.0f, 0.07f, wui::Token::None});
    ctx.FillRoundRect(b, 8.0f, Token(wui::Token::CardBackground));
    ctx.StrokeRect(b, Token(wui::Token::CardBorder), 1.0f, 8.0f);

    const auto hoverFill = [&](Button btn, const wui::Rect& r) {
        if (hoverButton_ == btn) ctx.FillRoundRect(r, 5.0f, Token(wui::Token::ControlFillHover));
    };
    const auto glyphButton = [&](Button btn, const std::wstring& glyph, wui::Color color) {
        const wui::Rect r = ButtonRect(btn);
        hoverFill(btn, r);
        ctx.DrawText(glyph, r, color, 12.5f, wui::WeightNormal, wui::TextAlign::Center, kUi);
    };
    glyphButton(Button::Prev, L"↑", Token(wui::Token::TextSecondary));
    glyphButton(Button::Next, L"↓", Token(wui::Token::TextSecondary));
    glyphButton(Button::Close, L"✕", Token(wui::Token::TextSecondary));

    // Regex toggle: .* lights up in accent when enabled.
    const wui::Rect regexRect = ButtonRect(Button::Regex);
    if (state_->findRegex) {
        ctx.FillRoundRect(regexRect, 5.0f, Token(wui::Token::Accent));
    } else {
        hoverFill(Button::Regex, regexRect);
    }
    ctx.DrawText(L".*", regexRect,
                 Token(state_->findRegex ? wui::Token::TextOnAccent : wui::Token::TextSecondary),
                 11.5f, wui::WeightNormal, wui::TextAlign::Center, kUi);

    // Chevron unfolds / folds the replace row.
    const wui::Rect chev = ButtonRect(Button::ToggleReplace);
    if (state_->findTab == 1) {
        ctx.FillRoundRect(chev, 5.0f, Token(wui::Token::ControlFill));
    } else {
        hoverFill(Button::ToggleReplace, chev);
    }
    {
        const float cx = chev.x + chev.w * 0.5f, cy = chev.y + chev.h * 0.5f;
        const wui::Color c = Token(wui::Token::TextSecondary);
        if (state_->findTab == 1) {
            ctx.DrawLine(wui::Point{cx - 4.0f, cy - 2.0f}, wui::Point{cx, cy + 2.0f}, c, 1.5f);
            ctx.DrawLine(wui::Point{cx, cy + 2.0f}, wui::Point{cx + 4.0f, cy - 2.0f}, c, 1.5f);
        } else {
            ctx.DrawLine(wui::Point{cx - 2.0f, cy - 4.0f}, wui::Point{cx + 2.0f, cy}, c, 1.5f);
            ctx.DrawLine(wui::Point{cx + 2.0f, cy}, wui::Point{cx - 2.0f, cy + 4.0f}, c, 1.5f);
        }
    }

    const Field active = ActiveField();
    const wui::Color accent = palette.colors[static_cast<int>(wui::Token::Accent)];
    const wui::Color fieldSelection{accent.r, accent.g, accent.b, 0.32f, wui::Token::None};
    const auto paintField = [&](Field which, const std::wstring& text,
                                const std::wstring& placeholder, float reserve) {
        const wui::Rect field = FieldRect(which);
        const bool focused = active == which;
        const wui::Color bg = Token(wui::Token::ControlFill);
        ctx.FillRoundRect(field, 5.0f, bg);
        if (focused) ctx.StrokeRect(field, Token(wui::Token::Accent), 1.2f, 5.0f);
        const float inset = TextInset(which);
        const float textW = std::max(10.0f, field.w - inset - reserve);
        ctx.PushClip(wui::Rect{field.x + 2.0f, field.y, inset + textW, field.h});
        if (focused && composition_.empty() && caretPos_ != selAnchor_) {
            const size_t lo = std::min(caretPos_, selAnchor_);
            const size_t hi = std::max(caretPos_, selAnchor_);
            const float x0 = field.x + inset + FindFieldTextWidth(text, lo);
            const float x1 = field.x + inset + FindFieldTextWidth(text, hi);
            ctx.FillRect(wui::Rect{x0, field.y + 5.0f, x1 - x0, field.h - 10.0f}, fieldSelection);
        }
        std::wstring shown = text;
        if (focused && !composition_.empty()) {
            shown.insert(std::min(caretPos_, shown.size()), composition_);
        }
        const wui::Rect textRect{field.x + inset, field.y, textW, field.h};
        ctx.DrawTextSingleLine(shown.empty() ? placeholder : shown,
                               wui::Rect{textRect.x, textRect.y, textW + 4.0f, textRect.h},
                               Token(shown.empty() ? wui::Token::TextSecondary
                                                   : wui::Token::TextPrimary),
                               12.5f, wui::WeightNormal, wui::TextAlign::Left, kUi);
        if (focused && composition_.empty()) {
            const float cx = std::min(field.x + inset +
                                      FindFieldTextWidth(shown, std::min(caretPos_, shown.size())),
                                      textRect.x + textW);
            ctx.DrawLine(wui::Point{cx, field.y + 6.0f}, wui::Point{cx, field.Bottom() - 6.0f},
                         Token(wui::Token::TextPrimary), 1.4f);
        }
        ctx.PopClip();

        if (which == Field::Replace) {
            // Swap icon: two opposing arrows, aligning text inset with Find's magnifier.
            const float ax = field.x + 8.0f, ay = field.y + field.h * 0.5f;
            const wui::Color c = Token(wui::Token::TextSecondary);
            ctx.DrawLine(wui::Point{ax, ay - 3.5f}, wui::Point{ax + 10.0f, ay - 3.5f}, c, 1.4f);
            ctx.DrawLine(wui::Point{ax + 7.5f, ay - 6.0f}, wui::Point{ax + 10.0f, ay - 3.5f}, c, 1.4f);
            ctx.DrawLine(wui::Point{ax + 7.5f, ay - 1.0f}, wui::Point{ax + 10.0f, ay - 3.5f}, c, 1.4f);
            ctx.DrawLine(wui::Point{ax, ay + 3.5f}, wui::Point{ax + 10.0f, ay + 3.5f}, c, 1.4f);
            ctx.DrawLine(wui::Point{ax + 2.5f, ay + 1.0f}, wui::Point{ax, ay + 3.5f}, c, 1.4f);
            ctx.DrawLine(wui::Point{ax + 2.5f, ay + 6.0f}, wui::Point{ax, ay + 3.5f}, c, 1.4f);
        }
        if (which == Field::Find) {
            // Magnifier glyph drawn from primitives (ring + handle), no icon font needed.
            const float mx = field.x + 13.0f, my = field.y + field.h * 0.5f;
            ctx.FillEllipse(wui::Rect{mx - 5.2f, my - 5.2f, 10.4f, 10.4f},
                            Token(wui::Token::TextSecondary));
            ctx.FillEllipse(wui::Rect{mx - 3.6f, my - 3.6f, 7.2f, 7.2f}, bg);
            ctx.DrawLine(wui::Point{mx + 3.5f, my + 3.5f}, wui::Point{mx + 6.5f, my + 6.5f},
                         Token(wui::Token::TextSecondary), 1.6f);
        }
    };

    paintField(Field::Find, state_->findText, L"查找...", CounterReserve());
    if (!state_->findText.empty()) {
        const std::wstring counter = state_->findMatchCount == 0
            ? L"0 / 0"
            : std::to_wstring(state_->findHit) + L" / " + std::to_wstring(state_->findMatchCount);
        const wui::Rect findField = FieldRect(Field::Find);
        ctx.DrawText(counter, wui::Rect{findField.Right() - 62.0f, findField.y, 54.0f, findField.h},
                     Token(wui::Token::TextSecondary), 11.5f, wui::WeightNormal,
                     wui::TextAlign::Right, kUi);
    }

    if (state_->findTab == 1) {
        paintField(Field::Replace, state_->replaceText, L"替换为...", 8.0f);
        const wui::Rect one = ButtonRect(Button::ReplaceOne);
        const wui::Rect all = ButtonRect(Button::ReplaceAll);
        for (const wui::Rect& r : {one, all}) {
            ctx.FillRoundRect(r, 5.0f, Token(wui::Token::ControlFill));
            ctx.StrokeRect(r, Token(wui::Token::CardBorder), 1.0f, 5.0f);
        }
        ctx.DrawText(L"替换", one, Token(wui::Token::TextPrimary), 11.5f,
                     wui::WeightNormal, wui::TextAlign::Center, kUi);
        ctx.DrawText(L"全部替换", all, Token(wui::Token::TextPrimary), 11.5f,
                     wui::WeightNormal, wui::TextAlign::Center, kUi);
    }
}

void FindBarWidget::OnPointerDown(const wui::Point& p) {
    SyncFieldState();
    dragging_ = false;
    const Button button = Hit(p);
    switch (button) {
        case Button::ToggleReplace:
            // Reveal or fold the replace row; the find field keeps focus.
            state_->findTab = state_->findTab == 1 ? 0 : 1;
            activeField_ = Field::Find;
            break;
        case Button::Regex:
            state_->findRegex = !state_->findRegex;
            CommitSearch();
            break;
        case Button::Prev: SearchNext(false); break;
        case Button::Next: SearchNext(true); break;
        case Button::ReplaceOne: state_->ReplaceCurrent(state_->replaceText); break;
        case Button::ReplaceAll: state_->ReplaceAll(state_->replaceText); break;
        case Button::Close:
            state_->findOpen = false;
            break;
        default:
            if (FieldRect(Field::Find).Contains(p)) {
                activeField_ = Field::Find;
                SyncFieldState();
                caretPos_ = selAnchor_ = IndexAtX(Field::Find, state_->findText, p.x);
                dragging_ = true;
            } else if (state_->findTab == 1 && FieldRect(Field::Replace).Contains(p)) {
                activeField_ = Field::Replace;
                SyncFieldState();
                caretPos_ = selAnchor_ = IndexAtX(Field::Replace, state_->replaceText, p.x);
                dragging_ = true;
            }
            break;
    }
    Invalidate(wui::AffectsRender);
}

void FindBarWidget::OnPointerMove(const wui::Point& p) {
    const Button hovered = Hit(p);
    if (hovered != hoverButton_) hoverButton_ = hovered;
    if (dragging_) {
        SyncFieldState();
        const Field active = ActiveField();
        if (active == Field::Find) {
            caretPos_ = IndexAtX(Field::Find, state_->findText, p.x);
        } else if (active == Field::Replace && state_->findTab == 1) {
            caretPos_ = IndexAtX(Field::Replace, state_->replaceText, p.x);
        }
    }
    Invalidate(wui::AffectsRender);
}

void FindBarWidget::OnPointerUp(const wui::Point& p) {
    (void)p;
    dragging_ = false;
}

void FindBarWidget::OnPointerLeave() {
    if (hoverButton_ != Button::None) {
        hoverButton_ = Button::None;
        Invalidate(wui::AffectsRender);
    }
}

bool FindBarWidget::OnKeyDown(int vk, int modifiers) {
    SyncFieldState();
    const bool ctrl = (modifiers & wui::ModCtrl) != 0;
    const bool shift = (modifiers & wui::ModShift) != 0;
    if (vk == wui::KeyEscape) { state_->findOpen = false; return true; }
    if (ctrl && (vk == 'A' || vk == 'a')) {
        selAnchor_ = 0;
        caretPos_ = ActiveText().size();
        return true;
    }
    if (ctrl && (vk == 'C' || vk == 'c' || vk == 'X' || vk == 'x')) {
        std::wstring& text = ActiveText();
        const size_t lo = std::min(caretPos_, selAnchor_);
        const size_t hi = std::max(caretPos_, selAnchor_);
        if (hi > lo) {
            const std::wstring picked = text.substr(lo, hi - lo);
            if (auto* cb = wui::ClipboardSystem::Get()) cb->SetText(picked);
            if (vk == 'X' || vk == 'x') {
                text.erase(lo, hi - lo);
                caretPos_ = selAnchor_ = lo;
                if (ActiveField() == Field::Find) CommitSearch();
            }
        }
        return true;
    }
    if (ctrl && (vk == 'V' || vk == 'v')) {
        if (auto* cb = wui::ClipboardSystem::Get()) {
            // Inputs are single-line: flatten tabs / line breaks to spaces and
            // drop other control characters from multi-line clipboard text.
            const std::wstring raw = cb->GetText();
            std::wstring cleaned;
            for (wchar_t c : raw) {
                if (c == L'\r') continue;
                if (c == L'\n' || c == L'\t') c = L' ';
                if (c < 0x20) continue;
                cleaned.push_back(c);
            }
            if (!cleaned.empty()) {
                InsertAtCaret(cleaned);
                if (ActiveField() == Field::Find) CommitSearch();
            }
        }
        return true;
    }
    if (vk == wui::KeyReturn) {
        if (ActiveField() == Field::Find) {
            SearchNext(!shift);
        } else if (ActiveField() == Field::Replace) {
            state_->ReplaceCurrent(state_->replaceText);
        }
        return true;
    }
    if (vk == VK_TAB) {
        if (state_->findTab == 1) {
            activeField_ = ActiveField() == Field::Find ? Field::Replace : Field::Find;
        } else {
            // Only one row visible: Tab never hides typing into a folded field.
            activeField_ = Field::Find;
        }
        return true;
    }
    if (vk == wui::KeyLeft || vk == wui::KeyRight ||
        vk == wui::KeyHome || vk == wui::KeyEnd) {
        const size_t n = ActiveText().size();
        size_t target = caretPos_;
        if (vk == wui::KeyLeft) target = caretPos_ > 0 ? caretPos_ - 1 : 0;
        else if (vk == wui::KeyRight) target = std::min(n, caretPos_ + 1);
        else if (vk == wui::KeyHome) target = 0;
        else target = n;
        if (!shift) selAnchor_ = target;
        caretPos_ = target;
        return true;
    }
    if (vk == wui::KeyBack || vk == wui::KeyDelete) {
        if (caretPos_ != selAnchor_) {
            EraseSelection();
        } else if (vk == wui::KeyBack) {
            std::wstring& text = ActiveText();
            if (caretPos_ > 0) {
                text.erase(caretPos_ - 1, 1);
                --caretPos_;
                selAnchor_ = caretPos_;
            }
        } else {
            std::wstring& text = ActiveText();
            if (caretPos_ < text.size()) {
                text.erase(caretPos_, 1);
                selAnchor_ = caretPos_;
            }
        }
        if (ActiveField() == Field::Find) CommitSearch();
        return true;
    }
    if (vk == wui::KeyUp) { SearchNext(false); return true; }
    if (vk == wui::KeyDown) { SearchNext(true); return true; }
    return false;
}

bool FindBarWidget::OnChar(wchar_t ch) {
    if (ch < 0x20 || !composition_.empty()) return false;
    SyncFieldState();
    InsertAtCaret(std::wstring(1, ch));
    if (ActiveField() == Field::Find) CommitSearch();
    return true;
}

wui::CompositionCaret FindBarWidget::ImeCaret() const {
    SyncFieldState();
    const Field active = ActiveField();
    const wui::Rect r = FieldRect(active);
    const std::wstring& text = active == Field::Replace
        ? state_->replaceText : state_->findText;
    const size_t at = std::min(caretPos_, text.size());
    const float cx = r.x + TextInset(active) + FindFieldTextWidth(text, at) +
                     FindFieldTextWidth(composition_, composition_.size());
    return {cx, r.y + 4.0f, r.h - 8.0f};
}

void FindBarWidget::SetComposition(const std::wstring& text) { composition_ = text; }

void FindBarWidget::CommitComposition(const std::wstring& text) {
    composition_.clear();
    if (!text.empty()) {
        SyncFieldState();
        InsertAtCaret(text);
        if (ActiveField() == Field::Find) CommitSearch();
    }
}

void FindBarWidget::CancelComposition() { composition_.clear(); }

// ===========================================================================
// AboutLayer
// ===========================================================================
AboutLayer::AboutLayer(std::wstring version) : version_(std::move(version)) {}

void AboutLayer::SetUpdateState(UpdateState state, std::wstring version,
                                std::wstring downloadUrl) {
    updateState_ = state;
    updateVersion_ = std::move(version);
    downloadUrl_ = std::move(downloadUrl);
    if (state != UpdateState::Available) {
        updateVersion_.clear();
        downloadUrl_.clear();
        hoverUpdate_ = false;
        pressedUpdate_ = false;
    }
}

wui::Rect AboutLayer::Card() const {
    constexpr float w = 460.0f;
    constexpr float h = 400.0f;
    return wui::Rect{bounds_.x + (bounds_.w - w) * 0.5f, bounds_.y + (bounds_.h - h) * 0.5f, w,
                     h};
}

wui::Rect AboutLayer::ButtonRect() const {
    const wui::Rect card = Card();
    return wui::Rect{card.Right() - 24.0f - 88.0f, card.Bottom() - 24.0f - 32.0f, 88.0f, 32.0f};
}

wui::Rect AboutLayer::WebsiteRect() const {
    const wui::Rect card = Card();
    return wui::Rect{card.x + 26.0f, card.y + 262.0f, card.w - 52.0f, 18.0f};
}

wui::Rect AboutLayer::UpdateButtonRect() const {
    const wui::Rect card = Card();
    return wui::Rect{card.Right() - 26.0f - 92.0f, card.y + 286.0f, 92.0f, 26.0f};
}

bool AboutLayer::OnPointerDown(const wui::Point& p) {
    pressedButton_ = ButtonRect().Contains(p);
    pressedWebsite_ = WebsiteRect().Contains(p);
    pressedUpdate_ = updateState_ == UpdateState::Available && UpdateButtonRect().Contains(p);
    return true; // modal: swallow every press
}

void AboutLayer::OnPointerUp(const wui::Point& p) {
    const bool wasButton = pressedButton_;
    const bool wasWebsite = pressedWebsite_;
    const bool wasUpdate = pressedUpdate_;
    pressedButton_ = false;
    pressedWebsite_ = false;
    pressedUpdate_ = false;
    if (wasWebsite && WebsiteRect().Contains(p)) {
        if (OnOpenWebsite) OnOpenWebsite();
        return;
    }
    if (wasUpdate && updateState_ == UpdateState::Available &&
        UpdateButtonRect().Contains(p)) {
        if (OnDownloadUpdate && !downloadUrl_.empty()) OnDownloadUpdate(downloadUrl_);
        return;
    }
    if (wasButton && ButtonRect().Contains(p)) active_ = false;
}

void AboutLayer::OnPointerMove(const wui::Point& p) {
    hoverButton_ = ButtonRect().Contains(p);
    hoverWebsite_ = WebsiteRect().Contains(p);
    hoverUpdate_ =
        updateState_ == UpdateState::Available && UpdateButtonRect().Contains(p);
}

bool AboutLayer::OnKeyDown(int vk, int /*modifiers*/) {
    if (vk == VK_ESCAPE || vk == VK_RETURN) active_ = false;
    return true; // modal: swallow every key
}

void AboutLayer::Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const auto token = [&palette](wui::Token t) { return palette.colors[static_cast<int>(t)]; };

    // Scrim: the card floats over the document instead of replacing it.
    ctx.FillRect(bounds_, Fixed(0.0f, 0.0f, 0.0f, 0.32f));
    const wui::Rect card = Card();
    ctx.FillRoundRect(card, 12.0f, token(wui::Token::CardBackground));
    ctx.StrokeRect(card, token(wui::Token::CardBorder), 1.0f, 12.0f);

    if (!logoTried_) {
        logo_ = LoadEmbeddedBitmap(kTitleIconResource);
        logoTried_ = true;
    }
    const wui::Rect logo{card.x + 26.0f, card.y + 24.0f, 46.0f, 46.0f};
    if (logo_) {
        ctx.DrawBitmap(logo_.get(), logo, nullptr);
    } else {
        // No resource (a stripped build): keep the block so the layout stays aligned.
        ctx.FillRoundRect(logo, 8.0f, token(wui::Token::Accent));
    }

    const float textX = logo.Right() + 16.0f;
    const wui::Color primary = token(wui::Token::TextPrimary);
    const wui::Color secondary = token(wui::Token::TextSecondary);
    ctx.DrawText(L"Jmark", wui::Rect{textX, logo.y - 2.0f, 240.0f, 30.0f}, primary, 21.0f,
                 wui::WeightSemiBold, wui::TextAlign::Left, kUi);
    ctx.DrawText(L"版本 " + version_, wui::Rect{textX, logo.y + 28.0f, 240.0f, 18.0f}, secondary,
                 12.0f, wui::WeightNormal, wui::TextAlign::Left, kUi);

    const float rule = card.y + 88.0f;
    ctx.DrawLine(wui::Point{card.x + 26.0f, rule}, wui::Point{card.Right() - 26.0f, rule},
                 token(wui::Token::CardBorder), 1.0f);

    const wchar_t* lines[] = {
        L"原生 Markdown 编辑器：C++20 / Win32 / Direct2D，无 WebView 依赖。",
        L"界面与渲染基于 Werfs 框架（wui::Widget + WAML + MVVM）。",
        L"",
        L"· 大文件不整体物化：4 KiB 分块 + 行索引",
        L"· 源码 / 分屏 / 即时三视图，目录 + 大纲",
        L"· 中文输入法、表格编辑、公式与 Mermaid",
        L"· 配置与草稿在 %USERPROFILE%\\.jmark",
    };
    const float textW = card.w - 52.0f;
    float y = rule + 12.0f;
    for (const wchar_t* line : lines) {
        if (*line != L'\0') {
            // Each line is fitted to the card: the description must never wrap, or the
            // second visual line lands on top of the next entry.
            ctx.DrawText(Ellipsize(line, 12.5f, wui::WeightNormal, kUi, textW),
                         wui::Rect{card.x + 26.0f, y, textW, 19.0f}, secondary, 12.5f,
                         wui::WeightNormal, wui::TextAlign::Left, kUi);
        }
        y += 21.0f;
    }

    static constexpr wchar_t kWebsite[] = L"官网 www.emsoro.cn";
    const wui::Rect link = WebsiteRect();
    const bool linkHot = hoverWebsite_ || pressedWebsite_;
    ctx.DrawText(kWebsite, link, token(wui::Token::Accent), 12.5f, wui::WeightNormal,
                 wui::TextAlign::Left, kUi);
    ctx.DrawLine(wui::Point{link.x, link.Bottom() - 2.0f},
                 wui::Point{link.x + MeasureText(kWebsite, 12.5f, wui::WeightNormal, kUi),
                            link.Bottom() - 2.0f},
                 token(wui::Token::Accent), linkHot ? 2.0f : 1.0f);

    // Update row: status text from the background apps.json check, plus the
    // download link once a newer version is known.
    std::wstring updateText;
    wui::Color updateColor = secondary;
    switch (updateState_) {
    case UpdateState::Checking:
        updateText = L"正在检查更新…";
        break;
    case UpdateState::UpToDate:
        updateText = L"已是最新版本";
        break;
    case UpdateState::Failed:
        updateText = L"检查更新失败";
        break;
    case UpdateState::Available:
        updateText = L"发现新版本 " + updateVersion_;
        updateColor = token(wui::Token::Accent);
        break;
    }
    const float updateRowY = card.y + 290.0f;
    const wui::Rect updateTextRect{card.x + 26.0f, updateRowY, card.w - 52.0f - 108.0f, 18.0f};
    ctx.DrawText(Ellipsize(updateText, 12.0f, wui::WeightNormal, kUi, updateTextRect.w),
                 updateTextRect, updateColor, 12.0f, wui::WeightNormal,
                 wui::TextAlign::Left, kUi);
    if (updateState_ == UpdateState::Available) {
        const wui::Rect updateButton = UpdateButtonRect();
        const bool updateHot = hoverUpdate_ || pressedUpdate_;
        ctx.FillRoundRect(updateButton, 6.0f,
                          token(updateHot ? wui::Token::ControlFillHover
                                          : wui::Token::Accent));
        ctx.DrawText(L"下载更新", updateButton,
                     token(updateHot ? wui::Token::TextPrimary
                                     : wui::Token::TextOnAccent),
                     12.0f, wui::WeightSemiBold, wui::TextAlign::Center, kUi);
    }

    const wui::Rect button = ButtonRect();
    const bool hot = hoverButton_ || pressedButton_;
    ctx.FillRoundRect(button, 6.0f, token(hot ? wui::Token::ControlFillHover
                                              : wui::Token::Accent));
    ctx.DrawText(L"确定", button,
                 token(hot ? wui::Token::TextPrimary : wui::Token::TextOnAccent), 12.5f,
                 wui::WeightSemiBold, wui::TextAlign::Center, kUi);
}

// ===========================================================================
// HelpLayer
// ===========================================================================
namespace {

struct HelpEntry {
    const wchar_t* label;
    std::vector<std::wstring> lines;   // primary column, mono on the syntax page
    std::vector<std::wstring> notes;   // secondary explanations under the lines
};

struct HelpPageData {
    const wchar_t* title;
    const wchar_t* subtitle;
    bool monoLines = false;
    std::vector<HelpEntry> entries;
    std::vector<std::wstring> notes;
};

const HelpPageData& HelpPageFor(HelpLayer::Page page) {
    static const HelpPageData syntax = {
        L"Markdown 输入语法",
        L"拖动鼠标选择文字，按 Ctrl+C 或“复制所选”复制选中的内容",
        true,
        {
            {L"标题", {L"# 一级    ## 二级    ### 三级（最多六级）"}, {}},
            {L"强调", {L"**粗体**    *斜体*    ~~删除线~~    `行内代码`"}, {}},
            {L"列表", {L"- 项目    1. 有序项    - [ ] 待办    - [x] 已完成"}, {}},
            {L"引用", {L"> 引用文字（可嵌套多层）"}, {}},
            {L"代码块", {L"```语言", L"写代码…", L"```"},
             {L"语言可选 cpp / java / go / python / javascript / rust / sql / json / mermaid；",
              L"写了语言就会按关键字着色"}},
            {L"表格", {L"| 表头 | 表头 |", L"| --- | --- |", L"| 数据 | 数据 |"}, {}},
            {L"分割线", {L"---    或    ***"}, {}},
            {L"链接 / 图片", {L"[文字](https://…)    ![说明](图片路径或 https://…)"}, {}},
            {L"数学公式", {L"$E=mc^2$  行内    $$  单独成块  $$"}, {}},
            {L"Mermaid", {L"```mermaid", L"flowchart TD", L"```"},
             {L"支持 flowchart TD / sequenceDiagram / mindmap / gantt"}},
        },
        {
            L"在正文上右键可插入标题 / 表格 / 代码段 / Mermaid / 链接 / 图片；在表格上右键插入/删除行列、清空选中区域；",
            L"预览表格：单元格内拖动只选文字，复制到光标处；越过边框才选单元格，按格复制粘贴。",
            L"即时模式与分栏预览中，点击代码块（含 Mermaid）右上角的语言标签可切换编程语言。",
        },
    };
    static const HelpPageData shortcuts = {
        L"Jmark 快捷键",
        L"拖动鼠标选择文字，按 Ctrl+C 或“复制所选”复制选中的内容",
        false,
        {
            {L"文件", {L"新建 Ctrl+N    打开 Ctrl+O    保存 Ctrl+S    另存为 Ctrl+Shift+S",
                       L"导出 PDF Ctrl+P    侧边栏 Ctrl+Shift+L    大纲 Ctrl+Shift+1    文件树 Ctrl+Shift+3"}, {}},
            {L"编辑", {L"撤销 Ctrl+Z    重做 Ctrl+Y / Ctrl+Shift+Z    全选 Ctrl+A",
                       L"复制 Ctrl+C    剪切 Ctrl+X    粘贴 Ctrl+V",
                       L"查找 Ctrl+F    替换 Ctrl+H    下一个 F3    上一个 Shift+F3"}, {}},
            {L"视图", {L"切换预览 Ctrl+E / Ctrl+Shift+V    源码模式 Ctrl+/",
                       L"分栏预览 Ctrl+Alt+\\    标题栏分屏图标循环切换三态",
                       L"视图菜单直接勾选 7 套颜色主题，无需循环点击"}, {}},
            {L"行内格式", {L"加粗 Ctrl+B    斜体 Ctrl+I    行内代码 Ctrl+`",
                           L"删除线 Ctrl+Shift+`    高亮 Ctrl+Shift+H    行内公式 Ctrl+M",
                           L"超链接 Ctrl+K    图片 Ctrl+Shift+I    清除样式 Ctrl+\\"}, {}},
            {L"标题与块", {L"标题 Ctrl+1…6    段落 Ctrl+0    升降级 Ctrl+= / Ctrl+-",
                           L"表格 Ctrl+Alt+T    代码块 Ctrl+Alt+C    公式块 Ctrl+Alt+B",
                           L"引用 Ctrl+Alt+Q    有序 Ctrl+Alt+O    无序 Ctrl+Alt+U",
                           L"任务 Ctrl+Alt+X    缩进 Ctrl+] / Ctrl+["}, {}},
            {L"其他", {L"正文右键：插入标题 / 表格 / 代码段 / Mermaid / 链接 / 图片",
                       L"表格右键：插入 / 删除行列、清空选中区域",
                       L"目录 tab 右键：打开文件夹 / 新建目录 / 资源管理器打开 / 复制路径",
                       L"条目右键：打开 / 新建文档或目录 / 原地重命名 / 删除；悬停显示完整路径",
                       L"拖拽 .md 文件到窗口打开；Ctrl+滚轮缩放字号"}, {}},
        },
        {
            L"编辑内容会自动保存到原文件；未命名文档保存在本地草稿中。",
            L"视图快捷键兼容 Typora / Obsidian / VSCode 习惯；帮助菜单含全部命令。",
        },
    };
    return page == HelpLayer::Page::Syntax ? syntax : shortcuts;
}

} // namespace

HelpLayer::HelpLayer(Page page) : page_(page) {}

wui::Rect HelpLayer::Card() const {
    const HelpPageData& data = HelpPageFor(page_);
    float contentH = 0.0f;
    for (const auto& entry : data.entries) {
        contentH += static_cast<float>(entry.lines.size()) * 18.0f;
        contentH += static_cast<float>(entry.notes.size()) * 17.0f;
        contentH += 8.0f;
    }
    const float notesH = static_cast<float>(data.notes.size()) * 17.0f;
    const float wantH = 86.0f + contentH + 16.0f + notesH + 70.0f;
    const float w = std::min(660.0f, std::max(320.0f, bounds_.w - 24.0f));
    const float h = std::min(wantH, std::max(240.0f, bounds_.h - 24.0f));
    return wui::Rect{bounds_.x + (bounds_.w - w) * 0.5f, bounds_.y + (bounds_.h - h) * 0.5f, w,
                     h};
}

wui::Rect HelpLayer::CopyRect() const {
    const wui::Rect close = CloseRect();
    return wui::Rect{close.x - 10.0f - 104.0f, close.y, 104.0f, 32.0f};
}

wui::Rect HelpLayer::CloseRect() const {
    const wui::Rect card = Card();
    return wui::Rect{card.Right() - 28.0f - 88.0f, card.Bottom() - 20.0f - 32.0f, 88.0f, 32.0f};
}

HelpLayer::Layout HelpLayer::BuildLayout() const {
    const wui::Rect card = Card();
    const HelpPageData& data = HelpPageFor(page_);
    Layout layout;
    const float padX = 28.0f;
    const float labelX = card.x + padX;
    const float codeX = card.x + 128.0f;
    float y = card.y + 86.0f;
    for (const auto& entry : data.entries) {
        layout.labels.push_back({entry.label, labelX, y, 18.0f});
        float cy = y;
        for (const auto& line : entry.lines) {
            layout.lines.push_back({line, codeX, cy, 18.0f, 12.5f, wui::WeightNormal,
                                    data.monoLines, wui::Token::TextPrimary});
            cy += 18.0f;
        }
        for (const auto& note : entry.notes) {
            layout.lines.push_back({note, codeX, cy, 17.0f, 11.5f, wui::WeightNormal, false,
                                    wui::Token::TextSecondary});
            cy += 17.0f;
        }
        y = cy + 8.0f;
    }
    layout.rule2Y = y + 6.0f;
    float noteY = layout.rule2Y + 10.0f;
    for (const auto& note : data.notes) {
        layout.lines.push_back({note, labelX, noteY, 17.0f, 11.5f, wui::WeightNormal, false,
                                wui::Token::TextSecondary});
        noteY += 17.0f;
    }
    return layout;
}

float HelpLayer::CharX(const LineBox& line, size_t ch) const {
    ch = std::min(ch, line.text.size());
    const std::wstring prefix = line.text.substr(0, ch);
    return line.x + MeasureText(prefix, line.fontSize, line.weight,
                                line.mono ? kMono : kUi);
}

HelpLayer::SelPos HelpLayer::PosAt(const wui::Point& p, const Layout& layout) const {
    if (layout.lines.empty()) return {};
    if (p.y < layout.lines.front().y) return {0, 0};
    const LineBox& last = layout.lines.back();
    if (p.y >= last.y + last.h) return {layout.lines.size() - 1, last.text.size()};
    size_t idx = layout.lines.size() - 1;
    for (size_t i = 0; i < layout.lines.size(); ++i) {
        if (p.y < layout.lines[i].y + layout.lines[i].h) {
            idx = i;
            break;
        }
    }
    const LineBox& line = layout.lines[idx];
    if (p.x <= line.x) return {idx, 0};
    std::wstring prefix;
    float prev = 0.0f;
    for (size_t i = 0; i < line.text.size(); ++i) {
        prefix.push_back(line.text[i]);
        const float w = MeasureText(prefix, line.fontSize, line.weight,
                                    line.mono ? kMono : kUi);
        if (p.x < line.x + w) {
            const float before = p.x - (line.x + prev);
            const float after = (line.x + w) - p.x;
            return {idx, before <= after ? i : i + 1};
        }
        prev = w;
    }
    return {idx, line.text.size()};
}

bool HelpLayer::HasSelection() const {
    return anchor_.line != focus_.line || anchor_.ch != focus_.ch;
}

std::wstring HelpLayer::SelectedText() const {
    if (!HasSelection()) return {};
    const Layout layout = BuildLayout();
    if (layout.lines.empty()) return {};
    const bool forward = anchor_.line < focus_.line ||
        (anchor_.line == focus_.line && anchor_.ch <= focus_.ch);
    SelPos lo = forward ? anchor_ : focus_;
    SelPos hi = forward ? focus_ : anchor_;
    lo.line = std::min(lo.line, layout.lines.size() - 1);
    hi.line = std::min(hi.line, layout.lines.size() - 1);
    std::wstring out;
    for (size_t i = lo.line; i <= hi.line; ++i) {
        const std::wstring& text = layout.lines[i].text;
        const size_t from = i == lo.line ? std::min(lo.ch, text.size()) : 0;
        const size_t to = i == hi.line ? std::min(hi.ch, text.size()) : text.size();
        if (to > from) out.append(text, from, to - from);
        if (i < hi.line) out.push_back(L'\n');
    }
    return out;
}

void HelpLayer::CopySelection() {
    if (!HasSelection()) return;
    const std::wstring text = SelectedText();
    if (text.empty()) return;
    bool ok = false;
    if (auto* cb = wui::ClipboardSystem::Get()) ok = cb->SetText(text);
    copied_ = ok;
}

void HelpLayer::ClearSelection() {
    anchor_ = {};
    focus_ = {};
    selecting_ = false;
    copied_ = false;
}

bool HelpLayer::OnPointerDown(const wui::Point& p) {
    if (CopyRect().Contains(p)) {
        pressedCopy_ = true;
        return true;
    }
    if (CloseRect().Contains(p)) {
        pressedClose_ = true;
        return true;
    }
    const Layout layout = BuildLayout();
    const SelPos pos = PosAt(p, layout);
    anchor_ = pos;
    focus_ = pos;
    selecting_ = true;
    copied_ = false;
    return true; // modal: swallow every press
}

void HelpLayer::OnPointerUp(const wui::Point& p) {
    const bool copy = pressedCopy_ && CopyRect().Contains(p) && HasSelection();
    const bool close = pressedClose_ && CloseRect().Contains(p);
    pressedCopy_ = false;
    pressedClose_ = false;
    selecting_ = false;
    if (copy) CopySelection();
    if (close) active_ = false;
}

void HelpLayer::OnPointerMove(const wui::Point& p) {
    hoverCopy_ = CopyRect().Contains(p);
    hoverClose_ = CloseRect().Contains(p);
    if (selecting_) {
        const Layout layout = BuildLayout();
        const SelPos pos = PosAt(p, layout);
        if (pos.line != focus_.line || pos.ch != focus_.ch) {
            focus_ = pos;
            copied_ = false;
        }
    }
}

bool HelpLayer::OnKeyDown(int vk, int modifiers) {
    if (modifiers & wui::ModCtrl) {
        if (vk == 'C' || vk == 'c') {
            CopySelection(); // selected range only; never copies the whole page
            return true;
        }
        if (vk == 'A' || vk == 'a') {
            const Layout layout = BuildLayout();
            if (!layout.lines.empty()) {
                anchor_ = {0, 0};
                focus_ = {layout.lines.size() - 1, layout.lines.back().text.size()};
                copied_ = false;
            }
            return true;
        }
    }
    if (vk == VK_ESCAPE || vk == VK_RETURN) active_ = false;
    return true; // modal: swallow every key
}

void HelpLayer::Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const auto token = [&palette](wui::Token t) { return palette.colors[static_cast<int>(t)]; };
    const wui::Color primary = token(wui::Token::TextPrimary);
    const wui::Color secondary = token(wui::Token::TextSecondary);
    const HelpPageData& data = HelpPageFor(page_);

    ctx.FillRect(bounds_, Fixed(0.0f, 0.0f, 0.0f, 0.32f));
    const wui::Rect card = Card();
    ctx.FillRoundRect(card, 12.0f, token(wui::Token::CardBackground));
    ctx.StrokeRect(card, token(wui::Token::CardBorder), 1.0f, 12.0f);

    const float padX = 28.0f;
    const float innerW = card.w - padX * 2.0f;
    ctx.DrawText(data.title, wui::Rect{card.x + padX, card.y + 22.0f, innerW, 24.0f},
                 primary, 17.0f, wui::WeightSemiBold, wui::TextAlign::Left, kUi);
    ctx.DrawText(data.subtitle, wui::Rect{card.x + padX, card.y + 48.0f, innerW, 18.0f},
                 secondary, 11.5f, wui::WeightNormal, wui::TextAlign::Left, kUi);
    const float rule1 = card.y + 74.0f;
    ctx.DrawLine(wui::Point{card.x + padX, rule1}, wui::Point{card.Right() - padX, rule1},
                 token(wui::Token::CardBorder), 1.0f);

    const Layout layout = BuildLayout();

    // Selection bands sit under the text, one rect per selected line range.
    if (HasSelection()) {
        const wui::Color base = token(wui::Token::Selection);
        const wui::Color highlight{base.r, base.g, base.b, 0.42f, wui::Token::None};
        const bool forward = anchor_.line < focus_.line ||
            (anchor_.line == focus_.line && anchor_.ch <= focus_.ch);
        const SelPos lo = forward ? anchor_ : focus_;
        const SelPos hi = forward ? focus_ : anchor_;
        for (size_t i = lo.line; i <= hi.line && i < layout.lines.size(); ++i) {
            const LineBox& line = layout.lines[i];
            const size_t from = i == lo.line ? std::min(lo.ch, line.text.size()) : 0;
            const size_t to = i == hi.line ? std::min(hi.ch, line.text.size()) : line.text.size();
            if (to <= from) continue;
            const float x0 = CharX(line, from);
            const float x1 = CharX(line, to);
            if (x1 > x0) {
                ctx.FillRect(wui::Rect{x0, line.y, x1 - x0, line.h}, highlight);
            }
        }
    }

    for (const auto& label : layout.labels) {
        ctx.DrawText(label.text, wui::Rect{label.x, label.y, 92.0f, label.h}, secondary, 12.5f,
                     wui::WeightSemiBold, wui::TextAlign::Left, kUi);
    }
    for (const auto& line : layout.lines) {
        const float avail = card.Right() - padX - line.x;
        const std::wstring shown = Ellipsize(
            line.text, line.fontSize, line.weight, line.mono ? kMono : kUi, avail);
        ctx.DrawText(shown, wui::Rect{line.x, line.y, avail, line.h}, token(line.token),
                     line.fontSize, line.weight, wui::TextAlign::Left,
                     line.mono ? kMono : kUi);
    }

    ctx.DrawLine(wui::Point{card.x + padX, layout.rule2Y},
                 wui::Point{card.Right() - padX, layout.rule2Y},
                 token(wui::Token::CardBorder), 1.0f);

    const wui::Rect copy = CopyRect();
    const wui::Rect close = CloseRect();
    const bool hasSel = HasSelection();
    const bool hotCopy = hasSel && (hoverCopy_ || pressedCopy_);
    ctx.FillRoundRect(copy, 6.0f, token(hotCopy ? wui::Token::ControlFillHover
                                        : hasSel ? wui::Token::Accent
                                                 : wui::Token::ControlFill));
    if (!hasSel) ctx.StrokeRect(copy, token(wui::Token::CardBorder), 1.0f, 6.0f);
    ctx.DrawText(copied_ ? L"已复制" : L"复制所选", copy,
                 token(hasSel ? (hotCopy ? wui::Token::TextPrimary : wui::Token::TextOnAccent)
                              : wui::Token::TextSecondary),
                 12.5f, wui::WeightSemiBold, wui::TextAlign::Center, kUi);
    const bool hotClose = hoverClose_ || pressedClose_;
    ctx.FillRoundRect(close, 6.0f, token(hotClose ? wui::Token::ControlFillHover
                                                  : wui::Token::ControlFill));
    ctx.StrokeRect(close, token(wui::Token::CardBorder), 1.0f, 6.0f);
    ctx.DrawText(L"关闭", close, primary, 12.5f, wui::WeightSemiBold, wui::TextAlign::Center,
                 kUi);
}

WelcomeWidget::WelcomeWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

void WelcomeWidget::SetRecent(std::vector<WelcomeRecent> recent) {
    recent_ = std::move(recent);
    Invalidate(wui::AffectsRender);
}

WelcomeWidget::Hit WelcomeWidget::HitAt(const wui::Point& p) const {
    for (size_t i = 0; i < buttonRects_.size(); ++i) {
        if (buttonRects_[i].Contains(p)) return {1, i};
    }
    for (size_t i = 0; i < recentRects_.size(); ++i) {
        if (recentRects_[i].Contains(p)) return {2, i};
    }
    return {};
}

void WelcomeWidget::OnPointerDown(const wui::Point& p) {
    pressed_ = -1;
    const Hit hit = HitAt(p);
    if (hit.kind == 0) return;
    pressed_ = hit.kind == 1 ? static_cast<int>(hit.index) : static_cast<int>(hit.index) + 100;
}

void WelcomeWidget::OnPointerUp(const wui::Point& p) {
    const int was = pressed_;
    pressed_ = -1;
    const Hit hit = HitAt(p);
    const int now = hit.kind == 0 ? -1
        : hit.kind == 1 ? static_cast<int>(hit.index)
                        : static_cast<int>(hit.index) + 100;
    if (was != now || now < 0) return;
    if (now < 100) {
        if (now == 0 && OnNew) OnNew();
        else if (now == 1 && OnOpen) OnOpen();
        else if (now == 2 && OnDemo) OnDemo();
    } else if (OnRecent) {
        const size_t index = static_cast<size_t>(now - 100);
        if (index < recent_.size()) OnRecent(recent_[index].path);
    }
}

void WelcomeWidget::OnPointerMove(const wui::Point& p) {
    const Hit hit = HitAt(p);
    const int next = hit.kind == 0 ? -1
        : hit.kind == 1 ? static_cast<int>(hit.index)
                        : static_cast<int>(hit.index) + 100;
    if (next != hover_) { hover_ = next; Invalidate(wui::AffectsRender); }
}

void WelcomeWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::AppBackground));

    const float cx = b.x + b.w * 0.5f;
    const float columnW = std::min(520.0f, b.w - 48.0f);
    const float left = cx - columnW * 0.5f;
    float y = b.y + std::max(56.0f, (b.h - 360.0f) * 0.38f);

    ctx.DrawText(L"Jmark", wui::Rect{left, y, columnW, 42},
                 Token(wui::Token::TextPrimary), 30.0f, wui::WeightBold,
                 wui::TextAlign::Center, kUi);
    y += 48.0f;
    ctx.DrawText(L"纯本地、单文件的 Markdown 编辑器", wui::Rect{left, y, columnW, 24},
                 Token(wui::Token::TextSecondary), 13.0f, wui::WeightNormal,
                 wui::TextAlign::Center, kUi);
    y += 40.0f;

    const wchar_t* labels[] = {L"新建文档  Ctrl+N", L"打开文件  Ctrl+O", L"查看示例"};
    const float widths[] = {176.0f, 176.0f, 120.0f};
    float total = 0.0f;
    for (float w : widths) total += w;
    total += 20.0f;
    float bx = cx - total * 0.5f;
    buttonRects_.clear();
    for (int i = 0; i < 3; ++i) {
        const wui::Rect r{bx, y, widths[i], 36.0f};
        buttonRects_.push_back(r);
        const bool active = hover_ == i || pressed_ == i;
        if (i == 0) {
            ctx.FillRoundRect(r, 7.0f, Token(active ? wui::Token::TextSecondary
                                                    : wui::Token::Accent));
            ctx.DrawText(labels[i], r, Token(wui::Token::TextOnAccent), 12.5f,
                         wui::WeightSemiBold, wui::TextAlign::Center, kUi);
        } else {
            ctx.FillRoundRect(r, 7.0f, Token(active ? wui::Token::ControlFill
                                                    : wui::Token::CardBackground));
            ctx.StrokeRect(r, Token(wui::Token::CardBorder), 1.0f, 7.0f);
            ctx.DrawText(labels[i], r, Token(wui::Token::TextPrimary), 12.5f,
                         wui::WeightNormal, wui::TextAlign::Center, kUi);
        }
        bx += widths[i] + 10.0f;
    }
    y += 56.0f;

    if (!recent_.empty()) {
        const float listW = std::min(420.0f, columnW);
        const float listX = cx - listW * 0.5f;
        ctx.DrawText(L"最近打开", wui::Rect{listX, y, listW, 18},
                     Token(wui::Token::TextDisabled), 11.5f, wui::WeightNormal,
                     wui::TextAlign::Left, kUi);
        y += 24.0f;
        recentRects_.clear();
        const size_t count = std::min<size_t>(6, recent_.size());
        for (size_t i = 0; i < count; ++i) {
            const wui::Rect r{listX, y, listW, 28.0f};
            recentRects_.push_back(r);
            const int idx = static_cast<int>(i) + 100;
            if (hover_ == idx || pressed_ == idx) {
                ctx.FillRoundRect(r, 6.0f, Token(wui::Token::ControlFill));
            }
            ctx.DrawText(recent_[i].name, wui::Rect{r.x + 8, r.y, r.w * 0.34f, r.h},
                         Token(wui::Token::TextPrimary), 12.5f, wui::WeightNormal,
                         wui::TextAlign::Left, kUi);
            ctx.DrawText(recent_[i].path, wui::Rect{r.x + 8 + r.w * 0.34f, r.y,
                                                    r.w * 0.66f - 8, r.h},
                         Token(wui::Token::TextDisabled), 11.5f, wui::WeightNormal,
                         wui::TextAlign::Right, kUi);
            y += 28.0f;
        }
    } else {
        recentRects_.clear();
    }

    ctx.DrawText(L"提示：把 .md 文件拖进窗口即可直接打开",
                 wui::Rect{left, b.Bottom() - 64.0f, columnW, 22},
                 Token(wui::Token::TextDisabled), 11.5f, wui::WeightNormal,
                 wui::TextAlign::Center, kUi);
}

// ===========================================================================
// TabBarWidget
// ===========================================================================
TabBarWidget::TabBarWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

void TabBarWidget::SetTabs(std::vector<Tab> tabs, size_t active) {
    tabs_ = std::move(tabs);
    active_ = tabs_.empty() ? 0 : std::min(active, tabs_.size() - 1);
    // A tab can disappear while its path tooltip is up; drop the hover so a
    // stale index cannot keep a tooltip for a document that is no longer open.
    if (hoverTab_ != -1) {
        hoverTab_ = -1;
        if (OnTabHover) OnTabHover(-1, {});
    }
    Invalidate(wui::AffectsRender);
}

float TabBarWidget::TabWidth(size_t i) const {
    (void)i;
    // Nine double-byte cells wide, plus the label inset and close-button zone.
    const float cell = MeasureText(L"中", 12.5f, wui::WeightNormal, kUi);
    const float natural = cell * 9.0f + 42.0f;
    const float count = static_cast<float>(tabs_.size());
    if (count <= 1.0f) return natural;
    // Share the strip with the new-tab button: as tabs pile up they narrow
    // instead of running underneath the button.
    const float start = state_->sidebarOpen ? 8.0f : 44.0f;
    constexpr float kPlusZone = 28.0f + 8.0f;
    const float avail = Bounds().w - start - kPlusZone -
                        (count - 1.0f) * kTabGap;
    return std::max(24.0f, std::min(natural, avail / count));
}

wui::Rect TabBarWidget::PlusRect() const {
    // Window space: pointer handlers also receive window-space coordinates.
    const wui::Rect b = Bounds();
    float x = b.x + (state_->sidebarOpen ? 8.0f : 44.0f);
    for (size_t i = 0; i < tabs_.size(); ++i) x += TabWidth(i) + kTabGap;
    constexpr float w = 28.0f;
    // Parked right after the last tab, matching the tab's full height.
    x = std::min(x, std::max(b.x, b.x + b.w - w - 6.0f));
    return wui::Rect{x, b.y + 4.0f, w, b.h - 8.0f};
}

int TabBarWidget::Hit(float x, float y) const {
    const wui::Rect b = Bounds();
    if (y < b.y || y > b.Bottom()) return -1;
    if (PlusRect().Contains(wui::Point{x, y})) return 3000;
    x -= b.x;
    y -= b.y;
    if (!state_->sidebarOpen && x >= 8.0f && x < 36.0f &&
        y >= 7.0f && y < 33.0f) return 3001;
    float tx = state_->sidebarOpen ? 8.0f : 44.0f;
    for (size_t i = 0; i < tabs_.size(); ++i) {
        const float w = TabWidth(i);
        if (x >= tx && x < tx + w) {
            if (x >= tx + w - 26.0f && x < tx + w - 4.0f && y >= 8.0f && y < 26.0f) {
                return static_cast<int>(2000 + i);
            }
            return static_cast<int>(1000 + i);
        }
        tx += w + kTabGap;
    }
    return -1;
}

bool TabBarWidget::IsInteractive(float x, float y) const { return Hit(x, y) >= 0; }

void TabBarWidget::OnContextMenu(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (hit >= 1000 && hit < 2000 && OnTabContextMenu) {
        OnTabContextMenu(hit - 1000, p);
    }
}

void TabBarWidget::OnPointerDown(const wui::Point& p) {
    pressed_ = Hit(p.x, p.y);
    if (pressed_ == 3000) {
        if (OnNewTab) OnNewTab();
        pressed_ = 0;
    } else if (pressed_ == 3001) {
        if (OnSidebarToggle) OnSidebarToggle();
        pressed_ = 0;
    } else if (pressed_ >= 2000 && OnTabClosed) {
        OnTabClosed(static_cast<size_t>(pressed_ - 2000));
        pressed_ = 0;
    }
}

void TabBarWidget::OnPointerUp(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (pressed_ >= 1000 && pressed_ == hit && OnTabSelected) {
        OnTabSelected(static_cast<size_t>(pressed_ - 1000));
    }
    pressed_ = 0;
}

void TabBarWidget::OnPointerMove(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (hit != hover_) { hover_ = hit; Invalidate(wui::AffectsRender); }
    // Both the tab body (1000+i) and its close button (2000+i) count as hovering
    // that tab; only the new-tab / sidebar hits do not.
    int tab = -1;
    if (hover_ >= 1000 && hover_ < 2000) tab = hover_ - 1000;
    else if (hover_ >= 2000 && hover_ < 3000) tab = hover_ - 2000;
    if (tab == hoverTab_) return;
    hoverTab_ = tab;
    if (!OnTabHover) return;
    if (tab < 0 || static_cast<size_t>(tab) >= tabs_.size()) {
        OnTabHover(-1, {});
        return;
    }
    // Anchor the tooltip at the tab's foot rather than the pointer so it does
    // not slide around while the cursor stays on the same tab.
    const wui::Rect b = Bounds();
    float x = b.x + (state_->sidebarOpen ? 8.0f : 44.0f);
    for (int i = 0; i < tab; ++i) x += TabWidth(static_cast<size_t>(i)) + kTabGap;
    OnTabHover(tab, wui::Point{x, b.Bottom()});
}

// The host tracks hover per widget: once the pointer crosses into the editor it
// only sends a leave, never another move. Without this the last hovered tab
// kept its highlight after the pointer was gone.
void TabBarWidget::OnPointerLeave() {
    wui::Widget::OnPointerLeave();
    if (hover_ != -1) { hover_ = -1; Invalidate(wui::AffectsRender); }
    if (hoverTab_ != -1) {
        hoverTab_ = -1;
        if (OnTabHover) OnTabHover(-1, {});
    }
}

void TabBarWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    // Overflowing tabs are clipped to the strip so they never paint over the
    // split-view button and window buttons to their right.
    ctx.PushClip(b);
    ctx.FillRect(b, Token(wui::Token::CardBackground));
    ctx.DrawLine(wui::Point{b.x, b.Bottom() - 1}, wui::Point{b.Right(), b.Bottom() - 1},
                 Token(wui::Token::CardBorder), 1.0f);
    // The active tab's outline reuses the strip's baseline colour so the tab
    // frame and the document's top border read as one continuous line.
    const wui::Color tabBorder = Token(wui::Token::CardBorder);

    if (!state_->sidebarOpen) {
        const wui::Rect toggle{b.x + 8.0f, b.y + 7.0f, 28.0f, 26.0f};
        DrawSidebarToggle(ctx, toggle, false, hover_ == 3001 || pressed_ == 3001);
    }
    float x = b.x + (state_->sidebarOpen ? 8.0f : 44.0f);
    float activeX = x;
    auto paintTab = [&](size_t i, float tx) {
        const float w = TabWidth(i);
        const wui::Rect r{tx, b.y + 4.0f, w, b.h - 8.0f};
        const bool active = i == active_;
        const bool hot = hover_ == static_cast<int>(1000 + i) ||
                         pressed_ == static_cast<int>(1000 + i);
        if (active) {
            const wui::Color page = Token(wui::Token::AppBackground);
            const wui::Color strip = Token(wui::Token::CardBackground);
            // The flare has to land on the strip's border line, not one pixel
            // below it, or the curve reads as sitting lower than the document's
            // top edge.
            const float baseline = b.Bottom() - 1.0f;
            const float left = r.x;
            const float right = r.Right();
            // The selected tab is a rounded rectangle whose body runs to the
            // strip's bottom edge, where it merges into the page below. Its two
            // lower corners flare outward through an inverted fillet, which is
            // what reads as the tab "flipping outward" into the editor.
            ctx.FillRoundRect(wui::Rect{left, r.y, r.w, b.Bottom() - r.y}, kTabTopRadius, page);
            ctx.FillRect(wui::Rect{left, b.Bottom() - kTabTopRadius, r.w, kTabTopRadius}, page);
            const auto flare = [&](bool leftSide) {
                const wui::Rect corner{leftSide ? left - kTabFlare : right,
                                       baseline - kTabFlare, kTabFlare, kTabFlare + 1.0f};
                ctx.FillRect(corner, page);
                // Carve the concave arc back out of the corner: the disc's centre
                // must match the outline arc's centre on both sides (left:
                // left - flare, right: right + flare), otherwise the fill and
                // the drawn curve cross and leave a dark wedge or blunt end.
                ctx.PushClip(corner);
                const float cx = leftSide ? left - kTabFlare : right + kTabFlare;
                ctx.FillEllipse(wui::Rect{cx - kTabFlare, baseline - kTabFlare * 2.0f,
                                          kTabFlare * 2.0f, kTabFlare * 2.0f}, strip);
                ctx.PopClip();
            };
            flare(true);
            flare(false);
            // Open outline: it follows the flare curves so the tab's border melts
            // into the strip's baseline instead of ending in hard corners.
            std::vector<wui::Point> outline;
            outline.reserve(64);
            constexpr float pi = 3.14159265f;
            const auto arc = [&](float cx, float cy, float rad, float a0, float a1) {
                constexpr int steps = 10;
                for (int s = 0; s <= steps; ++s) {
                    const float a = a0 + (a1 - a0) * static_cast<float>(s) / steps;
                    outline.push_back(
                        wui::Point{cx + rad * std::cos(a), cy + rad * std::sin(a)});
                }
            };
            arc(left - kTabFlare, baseline - kTabFlare, kTabFlare, pi * 0.5f, 0.0f);
            outline.push_back(wui::Point{left, r.y + kTabTopRadius});
            arc(left + kTabTopRadius, r.y + kTabTopRadius, kTabTopRadius, pi, pi * 1.5f);
            outline.push_back(wui::Point{right - kTabTopRadius, r.y});
            arc(right - kTabTopRadius, r.y + kTabTopRadius, kTabTopRadius, pi * 1.5f, pi * 2.0f);
            outline.push_back(wui::Point{right, baseline - kTabFlare});
            arc(right + kTabFlare, baseline - kTabFlare, kTabFlare, pi, pi * 0.5f);
            for (size_t k = 1; k < outline.size(); ++k) {
                ctx.DrawLine(outline[k - 1], outline[k], tabBorder, 1.0f);
            }
        } else if (hot) {
            // Unselected tabs stay flat on the strip until the pointer enters;
            // only then do they get a background and a close affordance.
            ctx.FillRoundRect(r, kTabTopRadius, Token(wui::Token::ControlFillHover));
        }
        // The label must stay on ONE line: DrawText wraps by default, and the old
        // cell-count estimate (every ASCII glyph = half a CJK cell) was wide of the
        // mark for upper-case names, so a long tab title wrapped and its second line
        // painted an ellipsis under the first. Fit against the real measured width and
        // clip the run as a backstop.
        const int labelWeight = active ? wui::WeightSemiBold : wui::WeightNormal;
        const float labelW = std::max(0.0f, r.w - 34.0f);
        const float dotW = tabs_[i].dirty ? MeasureText(L" •", 12.5f, labelWeight, kUi) : 0.0f;
        std::wstring label =
            Ellipsize(tabs_[i].title, 12.5f, labelWeight, kUi, std::max(0.0f, labelW - dotW));
        if (tabs_[i].dirty) label += L" •";
        ctx.PushClip(r);
        ctx.DrawText(label, wui::Rect{r.x + 8.0f, r.y, labelW, r.h},
                     Token(active ? wui::Token::TextPrimary : wui::Token::TextSecondary),
                     12.5f, labelWeight, wui::TextAlign::Left, kUi);
        ctx.PopClip();
        if (active || hot) {
            const wui::Color ink = Token(active ? wui::Token::TextPrimary
                                                : wui::Token::TextSecondary);
            const float cx = r.Right() - 15.0f;
            const float cy = r.y + r.h * 0.5f;
            ctx.DrawLine(wui::Point{cx - 4.0f, cy - 4.0f}, wui::Point{cx + 4.0f, cy + 4.0f}, ink, 1.2f);
            ctx.DrawLine(wui::Point{cx + 4.0f, cy - 4.0f}, wui::Point{cx - 4.0f, cy + 4.0f}, ink, 1.2f);
        }
    };
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (i == active_) activeX = x;
        else paintTab(i, x);
        x += TabWidth(i) + kTabGap;
    }
    if (!tabs_.empty() && active_ < tabs_.size()) paintTab(active_, activeX);
    // The active tab's outward flare reaches into the neighbouring gap, so a
    // hovered neighbour is repainted on top to keep its rounded corner intact.
    const int hotInactive = (hover_ >= 1000 && hover_ < 2000) ? hover_ - 1000
                          : (pressed_ >= 1000 && pressed_ < 2000) ? pressed_ - 1000
                          : -1;
    if (hotInactive >= 0 && static_cast<size_t>(hotInactive) != active_ &&
        static_cast<size_t>(hotInactive) < tabs_.size()) {
        float hx = b.x + (state_->sidebarOpen ? 8.0f : 44.0f);
        for (size_t k = 0; k < static_cast<size_t>(hotInactive); ++k) {
            hx += TabWidth(k) + kTabGap;
        }
        paintTab(static_cast<size_t>(hotInactive), hx);
    }

    const bool newHot = hover_ == 3000 || pressed_ == 3000;
    // Sits immediately after the last tab and matches the tab's height, so its
    // hover fill lines up with the tab highlights.
    const wui::Rect plus = PlusRect();
    if (newHot) ctx.FillRoundRect(plus, 5.0f, Token(wui::Token::ControlFillHover));
    const wui::Color ink = Token(wui::Token::TextPrimary);
    const float px = plus.x + plus.w * 0.5f;
    const float py = plus.y + plus.h * 0.5f;
    ctx.DrawLine(wui::Point{px - 5.0f, py}, wui::Point{px + 5.0f, py}, ink, 1.3f);
    ctx.DrawLine(wui::Point{px, py - 5.0f}, wui::Point{px, py + 5.0f}, ink, 1.3f);
    ctx.PopClip();
}

// ===========================================================================
// SidebarWidget
// ===========================================================================
SidebarWidget::SidebarWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

void SidebarWidget::SetRoot(const std::wstring& dir) {
    if (root_ == dir) return;
    root_ = dir;
    collapsed_.clear();
    // First-level directories start collapsed; once one is expanded its own
    // children still use the normal expanded-by-default behaviour.
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root(root_);
    if (fs::is_directory(root, ec)) {
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            const std::wstring name = it->path().filename().wstring();
            if (name.empty() || name[0] == L'.' || name == L"build" ||
                name == L"node_modules") continue;
            if (it->is_directory(ec)) collapsed_.insert(it->path().wstring());
        }
    }
    scroll_ = 0.0f;
    Rebuild();
    Invalidate(wui::AffectsRender);
}

void SidebarWidget::Refresh() {
    Rebuild();
    Invalidate(wui::AffectsRender);
}

void SidebarWidget::Rebuild() {
    items_.clear();
    if (root_.empty()) return;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root(root_);
    if (!fs::is_directory(root, ec)) return;

    std::function<void(const fs::path&, int)> walk = [&](const fs::path& dir, int depth) {
        std::vector<fs::directory_entry> entries;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const std::wstring name = it->path().filename().wstring();
            if (name.empty() || name[0] == L'.' || name == L"build" ||
                name == L"node_modules") continue;
            entries.push_back(*it);
        }
        std::sort(entries.begin(), entries.end(), [](const fs::directory_entry& a,
                                                     const fs::directory_entry& b) {
            const bool ad = a.is_directory();
            const bool bd = b.is_directory();
            if (ad != bd) return ad;
            return a.path().filename().wstring() < b.path().filename().wstring();
        });
        for (const auto& entry : entries) {
            if (items_.size() >= 500) return;
            const fs::path path = entry.path();
            const std::wstring full = path.wstring();
            const std::wstring name = path.filename().wstring();
            if (entry.is_directory()) {
                items_.push_back({full, name, depth, true, collapsed_.count(full) == 0});
                if (collapsed_.count(full) == 0) walk(path, depth + 1);
            } else {
                // The tree is a Markdown workspace: directories plus .md files,
                // everything else stays hidden.
                std::wstring ext = path.extension().wstring();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
                if (ext == L".md" || ext == L".markdown") {
                    items_.push_back({full, name, depth, false, false});
                }
            }
        }
    };
    walk(root, 0);
}

void SidebarWidget::EnsureOutline() const {
    const Doc& doc = state_->doc;
    if (outlineRevision_ != doc.revision || outlineBlocks_ > doc.blocks.size()) {
        outlineRevision_ = doc.revision;
        outlineBlocks_ = 0;
        outline_.clear();
    }
    for (size_t i = outlineBlocks_; i < doc.blocks.size(); ++i) {
        const Block& block = doc.blocks[i];
        if (block.kind == BlockKind::Heading) {
            outline_.push_back({i, std::min(block.level, 5)});
        }
    }
    // The parser can still turn the last block it appended from a paragraph
    // into a setext heading on the next frame without changing the block count.
    if (outlineBlocks_ > 0 && outlineBlocks_ <= doc.blocks.size()) {
        const size_t last = outlineBlocks_ - 1;
        const Block& block = doc.blocks[last];
        if (block.kind == BlockKind::Heading &&
            (outline_.empty() || outline_.back().block != last)) {
            outline_.push_back({last, std::min(block.level, 5)});
        }
    }
    outlineBlocks_ = doc.blocks.size();
}

int SidebarWidget::Hit(float x, float y) const {
    const wui::Rect b = Bounds();
    x -= b.x;
    y -= b.y;
    if (y < 0 || y > b.h) return -1;
    if (y >= 7.0f && y < 33.0f) {
        if (x >= b.w - 68.0f && x < b.w - 40.0f) return 2; // new document
        if (x >= b.w - 36.0f && x < b.w - 8.0f) return 3;   // collapse
        if (x >= 12.0f && x < 68.0f) return 0;
        if (x >= 80.0f && x < 136.0f) return 1;
    }
    if (y < 36.0f) return -1;
    size_t count = items_.size();
    if (state_->sidebarPage != 0) {
        EnsureOutline();
        count = outline_.size();
    }
    const float maxScroll = std::max(0.0f, static_cast<float>(count) * 26.0f - (b.h - 36.0f));
    const float localY = y - 36.0f + std::min(scroll_, maxScroll);
    if (localY < 0.0f) return -1;
    const size_t index = static_cast<size_t>(localY / 26.0f);
    if (index >= count) return -1;
    return static_cast<int>(100 + index);
}

bool SidebarWidget::IsInteractive(float x, float y) const {
    const wui::Rect b = Bounds();
    if (b.w <= 0.0f || b.h <= 0.0f) return false;
    return x >= b.x && x <= b.Right() && y >= b.y && y <= b.Bottom();
}

void SidebarWidget::OnPointerDown(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    // Clicking another row commits the in-place edit (Home/End/left/right keys
    // also work, so clicking away is the natural "accept" gesture).
    if (inlineEdit_.active &&
        !(state_->sidebarPage == 0 &&
          hit == 100 + static_cast<int>(inlineEdit_.row))) {
        FinishInlineEdit(true);
        pressed_ = -1; // Rebuild may reorder items; swallow this click.
        return;
    }
    pressed_ = hit;
}

void SidebarWidget::OnPointerUp(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (inlineEdit_.active && pressed_ == 100 + static_cast<int>(inlineEdit_.row)) {
        const wui::Rect r = InlineRect(inlineEdit_.row);
        const float localX = Bounds().x + p.x - (r.x + 4.0f);
        size_t best = 0;
        float bestDiff = std::fabs(localX);
        for (size_t i = 1; i <= inlineEdit_.text.size(); ++i) {
            const float w = MeasureText(inlineEdit_.text.substr(0, i),
                                        12.0f, wui::WeightNormal, kUi);
            const float d = std::fabs(localX - w);
            if (d < bestDiff) { bestDiff = d; best = i; }
        }
        inlineEdit_.caret = inlineEdit_.selAnchor = best;
        Invalidate(wui::AffectsRender);
        pressed_ = -1;
        return;
    }
    if (pressed_ != hit) { pressed_ = -1; return; }
    if (pressed_ == 0 || pressed_ == 1) {
        state_->sidebarPage = pressed_;
        Invalidate(wui::AffectsRender);
    } else if (pressed_ == 2) {
        if (OnNewDoc) OnNewDoc(root_);
    } else if (pressed_ == 3) {
        if (OnSidebarToggle) OnSidebarToggle();
    } else if (pressed_ >= 100) {
        const size_t index = static_cast<size_t>(pressed_ - 100);
        if (state_->sidebarPage == 0) {
            if (index < items_.size()) {
                if (items_[index].dir) {
                    if (collapsed_.count(items_[index].path)) collapsed_.erase(items_[index].path);
                    else collapsed_.insert(items_[index].path);
                    Rebuild();
                } else if (OnOpenFile) {
                    OnOpenFile(items_[index].path);
                }
            }
        } else {
            EnsureOutline();
            if (index < outline_.size()) {
                const size_t blockIndex = outline_[index].block;
                if (blockIndex < state_->doc.blocks.size() && OnOutlineJump) {
                    OnOutlineJump(state_->doc.blocks[blockIndex].lineBegin);
                }
            }
        }
    }
    pressed_ = -1;
}

void SidebarWidget::OnPointerMove(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (hit != hover_) {
        hover_ = hit;
        Invalidate(wui::AffectsRender);
        if (OnItemHover) {
            if (state_->sidebarPage == 0 && hit >= 100 &&
                !inlineEdit_.active) {
                const size_t index = static_cast<size_t>(hit - 100);
                if (index < items_.size()) {
                    const wui::Rect r = InlineRect(index);
                    OnItemHover(static_cast<int>(index),
                                wui::Point{r.x + 4.0f, r.y + r.h});
                } else OnItemHover(-1, {});
            } else OnItemHover(-1, {});
        }
    }
}

void SidebarWidget::OnPointerLeave() {
    hover_ = -1;
    Invalidate(wui::AffectsRender);
    if (OnItemHover) OnItemHover(-1, {});
}

bool SidebarWidget::OnPointerWheel(float deltaLines) {
    scroll_ = std::max(0.0f, scroll_ - deltaLines * 26.0f);
    Invalidate(wui::AffectsRender);
    return true;
}

void SidebarWidget::OnContextMenu(const wui::Point& p) {
    if (inlineEdit_.active) { FinishInlineEdit(true); }
    if (state_->sidebarPage != 0) return;
    const wui::Point anchor{Bounds().x + p.x, Bounds().y + p.y};
    const int hit = Hit(p.x, p.y);
    if (hit < 100) {
        // Right-click on the "目录" tab or blank area below the tree.
        if (OnFolderContextMenu) OnFolderContextMenu(anchor);
        return;
    }
    const size_t index = static_cast<size_t>(hit - 100);
    if (index >= items_.size()) {
        if (OnFolderContextMenu) OnFolderContextMenu(anchor);
        return;
    }
    if (OnContextMenuRequest) OnContextMenuRequest(items_[index].path, anchor);
}

wui::Rect SidebarWidget::InlineRect(size_t row) const {
    const wui::Rect b = Bounds();
    if (row >= items_.size()) return {};
    const float y = b.y + 36.0f + static_cast<float>(row) * 26.0f - scroll_;
    const float x = b.x + 10.0f + items_[row].depth * 14.0f + 16.0f - 4.0f;
    const float w = std::max(40.0f, b.Right() - 8.0f - x);
    return wui::Rect{x, y + 2.0f, w, 22.0f};
}

void SidebarWidget::BeginRename(const std::wstring& path) {
    if (state_->sidebarPage != 0) return;
    size_t row = items_.size();
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].path == path) { row = i; break; }
    }
    if (row >= items_.size()) return;
    const Item& item = items_[row];
    inlineEdit_ = InlineEdit{};
    inlineEdit_.active = true;
    inlineEdit_.creating = false;
    inlineEdit_.isDir = item.dir;
    inlineEdit_.path = item.path;
    inlineEdit_.name = item.name;
    inlineEdit_.text = item.name;
    inlineEdit_.row = row;
    // VSCode-style: select the stem only for files, keeping the extension intact;
    // select the entire name for folders.
    const size_t dot = item.dir ? std::wstring::npos : item.name.find_last_of(L'.');
    const size_t stem = (dot == std::wstring::npos || dot == 0) ? item.name.size() : dot;
    inlineEdit_.caret = stem;
    inlineEdit_.selAnchor = 0;
    const wui::Rect b = Bounds();
    const float rowTop = 36.0f + static_cast<float>(row) * 26.0f;
    const float maxScroll = std::max(0.0f, static_cast<float>(items_.size()) * 26.0f -
                                               (b.h - 36.0f));
    if (rowTop < scroll_ + 36.0f) scroll_ = std::max(0.0f, rowTop - 36.0f);
    if (rowTop + 26.0f > scroll_ + b.h) {
        scroll_ = std::clamp(rowTop + 26.0f - b.h, 0.0f, maxScroll);
    }
    Invalidate(wui::AffectsRender);
}

void SidebarWidget::BeginCreateFolder(const std::wstring& parentDir) {
    if (state_->sidebarPage != 0) return;
    // Insert a temporary blank row right under the parent directory.
    size_t insertAt = items_.size();
    int depth = 0;
    if (parentDir != root_ && !parentDir.empty()) {
        for (size_t i = 0; i < items_.size(); ++i) {
            if (items_[i].path == parentDir) {
                depth = items_[i].depth + 1;
                insertAt = i + 1;
                while (insertAt < items_.size() && items_[insertAt].depth > depth) ++insertAt;
                break;
            }
        }
    } else {
        insertAt = 0;
        while (insertAt < items_.size() && items_[insertAt].dir &&
               items_[insertAt].depth == 0) ++insertAt;
    }
    Item temp;
    temp.depth = depth;
    temp.dir = true;
    temp.expanded = false;
    items_.insert(items_.begin() + static_cast<std::ptrdiff_t>(insertAt), temp);
    inlineEdit_ = InlineEdit{};
    inlineEdit_.active = true;
    inlineEdit_.creating = true;
    inlineEdit_.isDir = true;
    inlineEdit_.path = parentDir;
    inlineEdit_.row = insertAt;
    inlineEdit_.caret = 0;
    inlineEdit_.selAnchor = 0;
    const wui::Rect b = Bounds();
    const float rowTop = 36.0f + static_cast<float>(insertAt) * 26.0f;
    const float maxScroll = std::max(0.0f, static_cast<float>(items_.size()) * 26.0f -
                                               (b.h - 36.0f));
    if (rowTop + 26.0f > scroll_ + b.h) {
        scroll_ = std::clamp(rowTop + 26.0f - b.h, 0.0f, maxScroll);
    }
    Invalidate(wui::AffectsRender);
}

void SidebarWidget::FinishInlineEdit(bool commit) {
    if (!inlineEdit_.active) return;
    const bool hasText = !inlineEdit_.text.empty() || !inlineEdit_.creating;
    if (commit && hasText && OnInlineCommit) {
        // Keep the editor open on rejection so the user can fix the name in place.
        if (!OnInlineCommit(inlineEdit_.path, inlineEdit_.name,
                            inlineEdit_.text, inlineEdit_.isDir)) return;
    }
    inlineEdit_.active = false;
    inlineEdit_.composition.clear();
    // Rebuild drops the temporary blank row and re-reads authoritative names.
    Rebuild();
    Invalidate(wui::AffectsRender);
}

void SidebarWidget::EraseInlineSelection() {
    const size_t lo = std::min(inlineEdit_.caret, inlineEdit_.selAnchor);
    const size_t hi = std::max(inlineEdit_.caret, inlineEdit_.selAnchor);
    if (hi > lo) inlineEdit_.text.erase(lo, hi - lo);
    inlineEdit_.caret = inlineEdit_.selAnchor = lo;
}

void SidebarWidget::InsertAtInlineCaret(const std::wstring& s) {
    EraseInlineSelection();
    inlineEdit_.text.insert(inlineEdit_.caret, s);
    inlineEdit_.caret += s.size();
    inlineEdit_.selAnchor = inlineEdit_.caret;
}

bool SidebarWidget::OnKeyDown(int vk, int modifiers) {
    if (!inlineEdit_.active) return false;
    const bool ctrl = (modifiers & wui::ModCtrl) != 0;
    const bool shift = (modifiers & wui::ModShift) != 0;
    if (vk == wui::KeyEscape) { FinishInlineEdit(false); return true; }
    if (vk == wui::KeyReturn) { FinishInlineEdit(true); return true; }
    if (ctrl && (vk == 'A' || vk == 'a')) {
        inlineEdit_.selAnchor = 0;
        inlineEdit_.caret = inlineEdit_.text.size();
        return true;
    }
    if (vk == wui::KeyLeft || vk == wui::KeyRight ||
        vk == wui::KeyHome || vk == wui::KeyEnd) {
        const size_t n = inlineEdit_.text.size();
        size_t target = inlineEdit_.caret;
        if (vk == wui::KeyLeft) target = target > 0 ? target - 1 : 0;
        else if (vk == wui::KeyRight) target = std::min(n, target + 1);
        else if (vk == wui::KeyHome) target = 0;
        else target = n;
        if (!shift) inlineEdit_.selAnchor = target;
        inlineEdit_.caret = target;
        Invalidate(wui::AffectsRender);
        return true;
    }
    if (vk == wui::KeyBack || vk == wui::KeyDelete) {
        if (inlineEdit_.caret != inlineEdit_.selAnchor) EraseInlineSelection();
        else if (vk == wui::KeyBack && inlineEdit_.caret > 0) {
            inlineEdit_.text.erase(inlineEdit_.caret - 1, 1);
            --inlineEdit_.caret;
            inlineEdit_.selAnchor = inlineEdit_.caret;
        } else if (vk == wui::KeyDelete && inlineEdit_.caret < inlineEdit_.text.size()) {
            inlineEdit_.text.erase(inlineEdit_.caret, 1);
            inlineEdit_.selAnchor = inlineEdit_.caret;
        }
        Invalidate(wui::AffectsRender);
        return true;
    }
    return false;
}

bool SidebarWidget::OnChar(wchar_t ch) {
    if (!inlineEdit_.active || ch < 0x20 || !inlineEdit_.composition.empty()) return false;
    InsertAtInlineCaret(std::wstring(1, ch));
    Invalidate(wui::AffectsRender);
    return true;
}

wui::CompositionCaret SidebarWidget::ImeCaret() const {
    const wui::Rect r = InlineRect(inlineEdit_.row);
    const size_t at = std::min(inlineEdit_.caret, inlineEdit_.text.size());
    const float cx = r.x + 4.0f +
        MeasureText(inlineEdit_.text.substr(0, at), 12.0f, wui::WeightNormal, kUi) +
        MeasureText(inlineEdit_.composition, 12.0f, wui::WeightNormal, kUi);
    return {cx, r.y + 1.0f, r.h - 2.0f};
}

void SidebarWidget::SetComposition(const std::wstring& text) {
    inlineEdit_.composition = text;
    Invalidate(wui::AffectsRender);
}

void SidebarWidget::CommitComposition(const std::wstring& text) {
    inlineEdit_.composition.clear();
    if (!text.empty()) {
        InsertAtInlineCaret(text);
        Invalidate(wui::AffectsRender);
    }
}

void SidebarWidget::CancelComposition() {
    inlineEdit_.composition.clear();
    Invalidate(wui::AffectsRender);
}

void SidebarWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::CardBackground));
    ctx.DrawLine(wui::Point{b.Right() - 1, b.y}, wui::Point{b.Right() - 1, b.Bottom()},
                 Token(wui::Token::CardBorder), 1.0f);

    const wui::Rect toggle{b.x + b.w - 36.0f, b.y + 7.0f, 28.0f, 26.0f};
    DrawSidebarToggle(ctx, toggle, true, hover_ == 3 || pressed_ == 3);

    const wchar_t* pages[] = {L"目录", L"大纲"};
    for (int i = 0; i < 2; ++i) {
        const float x = b.x + (i == 0 ? 12.0f : 80.0f);
        const wui::Rect r{x, b.y + 7.0f, 56, 26};
        const bool active = state_->sidebarPage == i;
        const bool hot = hover_ == i || pressed_ == i;
        if (active || hot) {
            ctx.FillRoundRect(r, 5.0f, Token(hot ? wui::Token::ControlFillHover
                                                : wui::Token::ControlFill));
        }
        ctx.DrawText(pages[i], r, Token(active ? wui::Token::TextPrimary
                                              : wui::Token::TextSecondary),
                     12.5f, active ? wui::WeightSemiBold : wui::WeightNormal,
                     wui::TextAlign::Center, kUi);
    }
    const bool newHot = hover_ == 2 || pressed_ == 2;
    const wui::Rect plus{b.x + b.w - 68.0f, b.y + 6.0f, 28, 22};
    if (newHot) ctx.FillRoundRect(plus, 5.0f, Token(wui::Token::ControlFillHover));
    const wui::Color ink = Token(wui::Token::TextPrimary);
    const float px = plus.x + plus.w * 0.5f;
    const float py = plus.y + plus.h * 0.5f;
    ctx.DrawLine(wui::Point{px - 5.0f, py}, wui::Point{px + 5.0f, py}, ink, 1.3f);
    ctx.DrawLine(wui::Point{px, py - 5.0f}, wui::Point{px, py + 5.0f}, ink, 1.3f);

    auto drawRow = [&](const std::wstring& label, int depth, float y, bool hot, bool marker,
                       bool dir, bool expanded) {
        if (y < b.y + 30.0f || y > b.Bottom()) return;
        if (hot) ctx.FillRect(wui::Rect{b.x + 4.0f, y, b.w - 8.0f, 26.0f},
                              Token(wui::Token::ControlFill));
        const float x = b.x + 10.0f + depth * 14.0f;
        if (marker) {
            ctx.DrawText(dir ? (expanded ? L"⌄" : L">") : L"·",
                         wui::Rect{x, y, 14.0f, 26.0f}, Token(wui::Token::TextDisabled),
                         12.0f, wui::WeightNormal, wui::TextAlign::Center, kUi);
        }
        const float textX = x + (marker ? 16.0f : 0.0f);
        const float textW = std::max(0.0f, b.w - (textX - b.x) - 10.0f);
        // One line, ellipsised. Rows are a fixed 26 DIP pitch, so a label that was
        // allowed to wrap painted its second line over the row below (this is what
        // made a long outline heading look like it was overlapping its neighbour).
        const std::wstring shown =
            Ellipsize(label, 12.0f, wui::WeightNormal, kUi, textW);
        ctx.DrawText(shown, wui::Rect{textX, y, textW, 26.0f},
                     Token(wui::Token::TextSecondary), 12.0f, wui::WeightNormal,
                     wui::TextAlign::Left, kUi);
    };

    // Rows are painted in a fixed pitch and the last one may start above the bottom
    // edge: clip to the list region so a half row is cut by the panel instead of
    // bleeding into whatever is painted next.
    ctx.PushClip(wui::Rect{b.x, b.y + 30.0f, b.w, std::max(0.0f, b.h - 30.0f)});

    if (state_->sidebarPage == 0) {
        const float maxScroll = std::max(0.0f, static_cast<float>(items_.size()) * 26.0f -
                                               (b.h - 36.0f));
        scroll_ = std::clamp(scroll_, 0.0f, maxScroll);
        for (size_t i = 0; i < items_.size(); ++i) {
            const float y = b.y + 36.0f + static_cast<float>(i) * 26.0f - scroll_;
            if (inlineEdit_.active && i == inlineEdit_.row) {
                const wui::Rect r = InlineRect(i);
                ctx.FillRoundRect(r, 4.0f, Token(wui::Token::CardBackground));
                ctx.StrokeRect(r, Token(wui::Token::Accent), 1.3f, 4.0f);
                const std::wstring shown = inlineEdit_.text + inlineEdit_.composition;
                const float tx = r.x + 4.0f;
                const size_t lo = std::min(inlineEdit_.caret, inlineEdit_.selAnchor);
                const size_t hi = std::max(inlineEdit_.caret, inlineEdit_.selAnchor);
                const float wLo = MeasureText(shown.substr(0, std::min(lo, shown.size())),
                                              12.0f, wui::WeightNormal, kUi);
                const float wHi = MeasureText(shown.substr(0, std::min(hi, shown.size())),
                                              12.0f, wui::WeightNormal, kUi);
                if (hi > lo) {
                    ctx.FillRect(wui::Rect{tx + wLo, r.y + 2.0f,
                                           std::max(1.0f, wHi - wLo), r.h - 4.0f},
                                 Token(wui::Token::Selection));
                }
                ctx.DrawText(shown, wui::Rect{tx, r.y, r.w - 8.0f, r.h},
                             Token(wui::Token::TextPrimary), 12.0f, wui::WeightNormal,
                             wui::TextAlign::Left, kUi);
                const float caretX = tx +
                    MeasureText(shown.substr(0, std::min(inlineEdit_.caret, shown.size())),
                                12.0f, wui::WeightNormal, kUi);
                ctx.DrawLine(wui::Point{caretX, r.y + 3.0f},
                             wui::Point{caretX, r.y + r.h - 3.0f},
                             Token(wui::Token::Accent), 1.3f);
                continue;
            }
            drawRow(items_[i].name, items_[i].depth, y,
                    hover_ == static_cast<int>(100 + i), true,
                    items_[i].dir, items_[i].expanded);
        }
    } else {
        EnsureOutline();
        const size_t count = outline_.size();
        const float maxScroll = std::max(0.0f, static_cast<float>(count) * 26.0f -
                                               (b.h - 36.0f));
        scroll_ = std::clamp(scroll_, 0.0f, maxScroll);
        // Only materialise labels for rows that intersect the panel. Slicing
        // and widening every heading in a 100 MB outline cost ~50 ms per paint
        // even though a 26 px row pitch shows a few dozen of them.
        const size_t firstRow = scroll_ > 0.0f
            ? static_cast<size_t>(scroll_ / 26.0f) : 0;
        const size_t span = static_cast<size_t>(std::max(0.0f, b.h - 36.0f) / 26.0f) + 2;
        const size_t endRow = std::min(count, firstRow + span);
        for (size_t row = firstRow; row < endRow; ++row) {
            const size_t blockIndex = outline_[row].block;
            if (blockIndex >= state_->doc.blocks.size()) continue;
            const Block& block = state_->doc.blocks[blockIndex];
            const float y = b.y + 36.0f + static_cast<float>(row) * 26.0f - scroll_;
            // A block's range ends at the START of the next line, so this slice
            // carries the trailing newline. Drawn into a one-line row that is a
            // second (empty) line -- and one more reason a long heading wrapped
            // instead of being ellipsised.
            std::wstring label = Widen(state_->buffer.Slice(
                block.contentStart,
                block.end > block.contentStart ? block.end - block.contentStart : 0));
            while (!label.empty() &&
                   (label.back() == L'\n' || label.back() == L'\r' ||
                    label.back() == L' ' || label.back() == L'\t')) {
                label.pop_back();
            }
            drawRow(label, outline_[row].level, y,
                    hover_ == static_cast<int>(100 + row), false, false, false);
        }
    }
    ctx.PopClip();
}

RootWidget::RootWidget(std::shared_ptr<AppState> state, std::shared_ptr<TitleBarWidget> title,
    std::shared_ptr<ToolBarWidget> tools, std::shared_ptr<SourceEditorWidget> source,
    std::shared_ptr<PreviewWidget> preview, std::shared_ptr<SplitterWidget> splitter,
    std::shared_ptr<StatusBarWidget> status, std::shared_ptr<FindBarWidget> find,
    std::shared_ptr<WelcomeWidget> welcome, std::shared_ptr<TabBarWidget> tabs,
    std::shared_ptr<SidebarWidget> sidebar)
    : state_(std::move(state)), title_(std::move(title)), tools_(std::move(tools)),
      source_(std::move(source)), preview_(std::move(preview)),
      splitter_(std::move(splitter)), status_(std::move(status)), find_(std::move(find)),
      welcome_(std::move(welcome)), tabs_(std::move(tabs)), sidebar_(std::move(sidebar)) {
    AddChild(title_); AddChild(tabs_); AddChild(sidebar_); AddChild(tools_);
    AddChild(source_); AddChild(splitter_); AddChild(preview_);
    AddChild(status_); AddChild(find_); AddChild(welcome_);
}

wui::Size RootWidget::Measure(const wui::Size& available) {
    available_ = available;
    desired_ = available;
    return desired_;
}

void RootWidget::Arrange(const wui::Rect& rect) {
    Widget::Arrange(rect);
    const float y0 = rect.y;
    const wui::Rect emptyRect{0, 0, 0, 0};
    // The find bar is a floating card (like Obsidian's search bar, placed at the
    // bottom): it never shrinks the editor/preview area, it floats above them.
    const float workBottom = rect.Bottom() - kStatusH;
    const float sideW = state_->sidebarOpen ? kSidebarW : 0.0f;
    const float cx = rect.x + sideW;
    const float cw = std::max(1.0f, rect.w - sideW);

    // The directory occupies the full left column, including the first row, and
    // pushes the title/tab strip to its right.
    title_->Arrange(wui::Rect{cx, y0, cw, kTitleH});
    tabs_->Arrange(wui::Rect{cx, y0, std::max(1.0f, cw - kHeaderChromeW), kTitleH});
    tools_->Arrange(emptyRect); // toolbar retired; commands live in the bottom menu
    sidebar_->Arrange(state_->sidebarOpen
        ? wui::Rect{rect.x, y0, sideW, std::max(0.0f, workBottom - y0)} : emptyRect);

    const float contentY = y0 + kTitleH;
    const float contentH = std::max(0.0f, workBottom - contentY);
    status_->Arrange(wui::Rect{rect.x, rect.Bottom() - kStatusH, rect.w, kStatusH});

    const float splitW = 8.0f;
    const float sourceW = std::max(1.0f, cw * state_->splitRatio - splitW * 0.5f);
    const wui::Rect empty{0, 0, 0, 0};
    if (state_->showWelcome) {
        welcome_->Arrange(wui::Rect{cx, contentY, cw, contentH});
        source_->Arrange(empty);
        splitter_->Arrange(empty);
        preview_->Arrange(empty);
        find_->Arrange(emptyRect);
        return;
    }
    welcome_->Arrange(empty);
    if (state_->findOpen) {
        const float cardW = std::min(find_->CardWidth(), std::max(240.0f, cw - 32.0f));
        const float cardH = find_->CardHeight();
        // Bottom-centred floating card, 12 DIP above the status bar.
        find_->Arrange(wui::Rect{cx + (cw - cardW) * 0.5f,
                                 workBottom - cardH - 12.0f, cardW, cardH});
    } else {
        find_->Arrange(empty);
    }
    if (state_->mode == Mode::Source) {
        source_->Arrange(wui::Rect{cx, contentY, cw, contentH});
        splitter_->Arrange(empty);
        preview_->Arrange(empty);
    } else if (state_->mode == Mode::Preview) {
        source_->Arrange(empty);
        splitter_->Arrange(empty);
        preview_->Arrange(wui::Rect{cx, contentY, cw, contentH});
    } else {
        source_->Arrange(wui::Rect{cx, contentY, sourceW, contentH});
        splitter_->Arrange(wui::Rect{cx + sourceW, contentY, splitW, contentH});
        preview_->Arrange(wui::Rect{cx + sourceW + splitW, contentY,
                                   std::max(1.0f, cw - sourceW - splitW), contentH});
    }
}

bool RootWidget::IsCaptionPoint(float x, float y) const {
    if (y < 0 || y > kTitleH) return false;
    if (sidebar_->IsInteractive(x, y)) return false;
    if (tabs_->IsInteractive(x, y)) return false;
    return !title_->IsInteractive(x, y);
}

} // namespace jrim


