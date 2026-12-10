// SPDX-License-Identifier: MIT
#include "Widgets.h"

#include <windows.h>
#undef DrawText

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cwctype>
#include <filesystem>
#include <limits>
#include <sstream>

#include "Core.h"
#include "Highlight.h"
#include "Image.h"
#include "MathRender.h"
#include "Mermaid.h"
#include "Table.h"

namespace jrim {
namespace {

constexpr float kTitleH = kTitleHeight;
constexpr float kWinButtonW = 32.0f;
constexpr float kWindowButtonsSpan = kWinButtonW * 3.0f;
constexpr float kMenuStart = 122.0f;
constexpr float kMenuStep = 54.0f;
constexpr float kMenuWidth = 44.0f;
constexpr float kModeButtonW = 74.0f;
constexpr float kModeButtonGap = 8.0f;
constexpr float kScrollbarW = 10.0f;
constexpr float kA4ContentW = 820.0f; // ~210 mm at 96 DPI; no paper chrome, just the column width
constexpr float kToolH = 0.0f; // toolbar commands now live in the menus
constexpr float kStatusH = 26.0f;
constexpr float kPreviewTopPad = 10.0f;
constexpr float kMonoSize = 13.0f;
constexpr float kBodySize = 14.0f;
constexpr float kTableRowH = 40.0f;
constexpr float kTableCellSize = 14.0f;
constexpr float kTableCellPadX = 14.0f;
const std::wstring kMono = L"Consolas";
const std::wstring kUi = L"Segoe UI";
const std::wstring kMath = L"Cambria Math";

// 20 = 即时渲染, 21 = 分栏切换; both sit left of the window buttons.
float ModeButtonX(int id, float windowWidth) {
    const float split = windowWidth - kWindowButtonsSpan - kModeButtonW - kModeButtonGap;
    return id == 21 ? split : split - kModeButtonW - kModeButtonGap;
}

wui::Color Token(wui::Token t) {
    wui::Color c{};
    c.a = 1.0f;
    c.token = t;
    return c;
}

wui::Color Fixed(float r, float g, float b, float a = 1.0f) {
    return wui::Color{r, g, b, a, wui::Token::None};
}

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

bool InScrollbar(const wui::Rect& b, const wui::Point& p) {
    return p.x >= b.Right() - kScrollbarW && p.x < b.Right() &&
           p.y >= b.y && p.y < b.Bottom();
}

void PaintScrollbar(wui::PaintCtx& ctx, const wui::Rect& b, float scroll,
                    float contentH, bool dragging) {
    const ScrollGeom g = ScrollGeomFor(b, scroll, contentH);
    ctx.FillRect(g.track, Token(wui::Token::ControlFill));
    ctx.FillRoundRect(g.thumb, 3.0f,
                      dragging ? Token(wui::Token::Accent) : Token(wui::Token::TextDisabled));
}

// Syntax colours come from each theme's --syntax-* variables in the first
// edition; EyeCare uses the forest/sepia reading palette instead.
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
        case Theme::EyeCare:return pick(0x2F6B45, 0x2C6E8F, 0x8A5A2B,
                                        0x3E7A4F, 0x78897B, 0x6A5A3C, 0x8A4A3A);
        case Theme::Dark:
            switch (k) {
                case TokKind::Keyword:  return Fixed(0.86f, 0.55f, 0.93f);
                case TokKind::Type:     return Fixed(0.42f, 0.78f, 0.98f);
                case TokKind::Number:   return Fixed(0.96f, 0.76f, 0.42f);
                case TokKind::String:   return Fixed(0.72f, 0.90f, 0.55f);
                case TokKind::Comment:  return Fixed(0.52f, 0.58f, 0.64f);
                case TokKind::Function: return Fixed(0.95f, 0.82f, 0.45f);
                case TokKind::Preproc:  return Fixed(0.95f, 0.55f, 0.45f);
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
        case Theme::EyeCare: return Rgb(0xECF3E8);
        case Theme::Paper:   return Rgb(0xF6F8F3);
        case Theme::Dark:    return Fixed(0.10f, 0.12f, 0.15f);
    }
    return Rgb(0xECF3E8);
}

wui::Color InlineCodeColor(Theme theme) {
    switch (theme) {
        case Theme::Bloom:   return Rgb(0xA61E5A);
        case Theme::Lilac:   return Rgb(0x6B21C8);
        case Theme::Mocha:   return Rgb(0x8A3E22);
        case Theme::Neon:    return Rgb(0x0B6BA8);
        case Theme::EyeCare: return Rgb(0xA24B32);
        case Theme::Paper:   return Rgb(0x2E7D5B);
        case Theme::Dark:    return Fixed(0.95f, 0.45f, 0.30f);
    }
    return Rgb(0xA24B32);
}

float MeasureText(const std::wstring& text, float size, int weight, const std::wstring& family) {
    if (auto* ts = wui::TextSystem::Get()) return ts->Measure(text, size, weight, family).w;
    return static_cast<float>(text.size()) * size * 0.56f;
}

float UiLineHeight(float size) {
    if (auto* ts = wui::TextSystem::Get()) return ts->LineHeight(size, kUi);
    return size * 1.35f;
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
            MeasureText(current + chunk, size, wui::WeightBold, kUi) > maxW) {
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
    size_t pos = first + 1;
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

size_t TableCaretInSpan(const std::string& line, const TableCellSpan& span, float targetX) {
    if (targetX <= 0.0f) return span.contentBegin;
    size_t i = span.contentBegin;
    std::wstring prefix;
    wchar_t ch = 0;
    while (i < span.contentEnd && NextUtf8(line, i, ch)) {
        const size_t before = i;
        prefix.push_back(ch);
        if (MeasureText(prefix, kTableCellSize, wui::WeightNormal, kUi) > targetX) {
            return before;
        }
    }
    return span.contentEnd;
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

struct Segment {
    std::wstring text;
    unsigned flags = 0;  // 1 bold, 2 italic, 4 strike, 8 code, 16 link, 32 highlight
};

bool MatchAhead(const std::string& s, size_t i, const char* token) {
    const size_t n = std::char_traits<char>::length(token);
    return i + n <= s.size() && s.compare(i, n, token) == 0;
}

// Small inline parser: delimiters are consumed, only the rendered text is kept.
std::vector<Segment> ParseInline(const std::string& s) {
    std::vector<Segment> out;
    auto append = [&](std::wstring text, unsigned flags) {
        if (text.empty()) return;
        if (!out.empty() && out.back().flags == flags) out.back().text += text;
        else out.push_back({std::move(text), flags});
    };
    size_t i = 0;
    std::wstring plain;
    auto flush = [&]() { append(plain, 0); plain.clear(); };
    while (i < s.size()) {
        if (MatchAhead(s, i, "**")) {
            const size_t end = s.find("**", i + 2);
            if (end != std::string::npos) {
                flush(); append(Widen(s.substr(i + 2, end - i - 2)), 1);
                i = end + 2; continue;
            }
        }
        if (MatchAhead(s, i, "~~")) {
            const size_t end = s.find("~~", i + 2);
            if (end != std::string::npos) {
                flush(); append(Widen(s.substr(i + 2, end - i - 2)), 4);
                i = end + 2; continue;
            }
        }
        if (MatchAhead(s, i, "==")) {
            const size_t end = s.find("==", i + 2);
            if (end != std::string::npos) {
                flush(); append(Widen(s.substr(i + 2, end - i - 2)), 32);
                i = end + 2; continue;
            }
        }
        if (s[i] == '`') {
            const size_t end = s.find('`', i + 1);
            if (end != std::string::npos) {
                flush(); append(Widen(s.substr(i + 1, end - i - 1)), 8);
                i = end + 1; continue;
            }
        }
        if (s[i] == '$') {
            const size_t end = s.find('$', i + 1);
            if (end != std::string::npos && end > i + 1) {
                flush(); append(MathToDisplay(Widen(s.substr(i + 1, end - i - 1))), 0);
                i = end + 1; continue;
            }
        }
        if (MatchAhead(s, i, "![")) {
            const size_t close = s.find(']', i + 2);
            const size_t paren = close == std::string::npos ? std::string::npos : s.find('(', close);
            const size_t end = paren == std::string::npos ? std::string::npos : s.find(')', paren);
            if (end != std::string::npos) {
                flush(); append(L"[图] " + Widen(s.substr(i + 2, close - i - 2)), 16);
                i = end + 1; continue;
            }
        }
        if (s[i] == '[') {
            const size_t close = s.find(']', i + 1);
            const size_t paren = close == std::string::npos ? std::string::npos : s.find('(', close);
            const size_t end = paren == std::string::npos ? std::string::npos : s.find(')', paren);
            if (end != std::string::npos) {
                flush(); append(Widen(s.substr(i + 1, close - i - 1)), 16);
                i = end + 1; continue;
            }
        }
        if (s[i] == '*' || s[i] == '_') {
            const char c = s[i];
            const size_t end = s.find(c, i + 1);
            if (end != std::string::npos && end > i + 1) {
                flush(); append(Widen(s.substr(i + 1, end - i - 1)), 2);
                i = end + 1; continue;
            }
        }
        wchar_t w = 0;
        if (NextUtf8(s, i, w)) plain.push_back(w);
        else break;
    }
    flush();
    return out;
}

struct RunLine {
    std::vector<std::pair<wui::Rect, std::wstring>> links;
};

// Draws styled segments with word/character wrapping. Returns the number of
// visual lines used and the bottom y.
float DrawSegments(wui::PaintCtx& ctx, const std::wstring& text, unsigned flags,
                   const wui::Rect& area, float& x, float& y, float lineH,
                   float fontSize, Theme theme,
                   std::vector<std::pair<wui::Rect, std::wstring>>* links) {
    if (text.empty()) return 0.0f;
    const bool dark = ThemeIsDark(theme);
    const int weight = (flags & 1) ? wui::WeightSemiBold : wui::WeightNormal;
    const std::wstring family = (flags & 8) ? kMono : kUi;
    const wui::Color base = (flags & 8) ? InlineCodeColor(theme)
                                        : Token(wui::Token::TextPrimary);
    wui::Color color = base;
    if (flags & 16) color = Token(wui::Token::Accent);
    if (flags & 32) color = dark ? Fixed(1.0f, 0.86f, 0.35f) : Rgb(0x8A5A2B);
    const float right = area.x + area.w;

    for (size_t i = 0; i < text.size();) {
        // Consume one word (or one char for CJK) so wrapping never breaks code.
        size_t j = i;
        bool cjk = text[i] > 0x2E80;
        while (j < text.size()) {
            const wchar_t c = text[j];
            if (c == L' ') { ++j; break; }
            if (cjk != (c > 0x2E80)) break;
            ++j;
        }
        std::wstring word = text.substr(i, j - i);
        float width = MeasureText(word, fontSize, weight, family);
        if (x + width > right && x > area.x) {
            x = area.x;
            y += lineH;
        }
        const wui::Rect r{x, y, width, lineH};
        ctx.DrawText(word, r, color, fontSize, weight, wui::TextAlign::Left, family);
        if (flags & 4) {
            ctx.DrawLine(wui::Point{x, y + lineH * 0.5f}, wui::Point{x + width, y + lineH * 0.5f},
                         color, 1.0f);
        }
        if (flags & 16 && links) links->push_back({r, word});
        x += width;
        i = j;
    }
    return 0.0f;
}

float LayoutSegments(wui::PaintCtx& ctx, const std::string& text, const wui::Rect& area,
                     float& y, float lineH, float fontSize, Theme theme,
                     std::vector<std::pair<wui::Rect, std::wstring>>* links = nullptr) {
    float x = area.x;
    const float startY = y;
    for (const auto& seg : ParseInline(text)) {
        DrawSegments(ctx, seg.text, seg.flags, area, x, y, lineH, fontSize, theme, links);
    }
    if (x > area.x) y += lineH;
    return y - startY;
}

} // namespace

// ===========================================================================
// TitleBarWidget
// ===========================================================================
TitleBarWidget::TitleBarWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

int TitleBarWidget::Hit(float x, float y) const {
    if (y < 0 || y > Bounds().h) return 0;
    const float w = Bounds().w;
    if (x >= w - kWindowButtonsSpan && x < w) {
        if (x < w - kWinButtonW * 2.0f) return 1;
        if (x < w - kWinButtonW) return 2;
        return 3;
    }
    for (int id : {20, 21}) {
        const float bx = ModeButtonX(id, w);
        if (x >= bx && x < bx + kModeButtonW) return id;
    }
    const float menus[] = {kMenuStart, kMenuStart + kMenuStep,
                       kMenuStart + kMenuStep * 2.0f, kMenuStart + kMenuStep * 3.0f};
    for (int i = 0; i < 4; ++i) {
        if (x >= menus[i] && x < menus[i] + kMenuWidth) return 10 + i;
    }
    return 0;
}

bool TitleBarWidget::IsInteractive(float x, float y) const {
    if (y < 0 || y > Bounds().h) return false;
    if (x >= Bounds().w - kWindowButtonsSpan) return true;
    return Hit(x, y) != 0 || x < kMenuStart;
}

void TitleBarWidget::OnPointerDown(const wui::Point& p) {
    pressed_ = Hit(p.x, p.y);
    if (pressed_ >= 10 && pressed_ <= 13 && OnMenu) {
        const float menus[] = {kMenuStart, kMenuStart + kMenuStep,
                       kMenuStart + kMenuStep * 2.0f, kMenuStart + kMenuStep * 3.0f};
        OnMenu(pressed_ - 10, wui::Point{Bounds().x + menus[pressed_ - 10], Bounds().Bottom()});
        pressed_ = 0;
    }
}

void TitleBarWidget::OnPointerUp(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (pressed_ && pressed_ == hit) {
        if (pressed_ <= 3 && onWindowButton_) {
            onWindowButton_(pressed_ - 2); // 1 -> -1 (min), 2 -> 0 (max), 3 -> 1 (close)
        } else if (pressed_ >= 20 && onModeButton_) {
            onModeButton_(pressed_ - 20); // 0 -> 即时渲染, 1 -> 分栏
        }
    }
    pressed_ = 0;
}

void TitleBarWidget::OnPointerMove(const wui::Point& p) {
    const int hit = Hit(p.x, p.y);
    if (hit != hover_) { hover_ = hit; Invalidate(wui::AffectsRender); }
}

void TitleBarWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::CardBackground));
    ctx.DrawLine(wui::Point{b.x, b.Bottom() - 1}, wui::Point{b.Right(), b.Bottom() - 1},
                 Token(wui::Token::CardBorder), 1.0f);

    if (!iconTried_) {
        iconTried_ = true;
        if (auto* images = wui::ImageService()) {
            wchar_t modulePath[MAX_PATH]{};
            const DWORD n = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
            if (n > 0 && n < MAX_PATH) {
                std::wstring dir(modulePath, n);
                const size_t slash = dir.find_last_of(L"\\/");
                if (slash != std::wstring::npos) dir.resize(slash + 1);
                icon_ = images->Load(wui::WideToUtf8(dir + L"jmark-title.png"));
            }
        }
    }
    if (icon_) {
        ctx.DrawBitmap(icon_.get(), wui::Rect{b.x + 10, b.y + 8, 24, 24});
    } else {
        ctx.FillRoundRect(wui::Rect{b.x + 12, b.y + 9, 22, 22}, 5.0f, Token(wui::Token::Accent));
        ctx.DrawText(L"J", wui::Rect{b.x + 12, b.y + 9, 22, 22}, Token(wui::Token::TextOnAccent),
                     14.0f, wui::WeightBold, wui::TextAlign::Center, kUi);
    }
    ctx.DrawText(L"JmarkRimix", wui::Rect{b.x + 40, b.y + 0, 76, b.h},
                 Token(wui::Token::TextPrimary), 13.0f, wui::WeightSemiBold,
                 wui::TextAlign::Left, kUi);

    const wchar_t* labels[] = {L"文件", L"编辑", L"视图", L"帮助"};
    const float menus[] = {kMenuStart, kMenuStart + kMenuStep,
                       kMenuStart + kMenuStep * 2.0f, kMenuStart + kMenuStep * 3.0f};
    for (int i = 0; i < 4; ++i) {
        const bool active = hover_ == 10 + i || pressed_ == 10 + i;
        if (active) ctx.FillRoundRect(wui::Rect{b.x + menus[i] - 2, b.y + 6,
                                              kMenuWidth + 2.0f, 27}, 4.0f,
                                      Token(wui::Token::ControlFillHover));
        ctx.DrawText(labels[i], wui::Rect{b.x + menus[i], b.y, kMenuWidth, b.h},
                     Token(wui::Token::TextPrimary), 12.5f, wui::WeightNormal,
                     wui::TextAlign::Center, kUi);
    }

    const float w = b.w;
    const float irX = ModeButtonX(20, w);
    const float splitX = ModeButtonX(21, w);

    std::wstring title = state_->fileName;
    if (state_->dirty) title += L" •";
    ctx.DrawText(title, wui::Rect{b.x + 352, b.y,
                                  std::max(1.0f, irX - 360.0f), b.h},
                 Token(wui::Token::TextSecondary), 12.5f, wui::WeightNormal,
                 wui::TextAlign::Center, kUi);

    auto modeButton = [&](int id, float x, const wchar_t* label, bool active, bool splitIcon) {
        const wui::Rect r{b.x + x, b.y + 7, kModeButtonW, b.h - 14};
        const bool hot = hover_ == id || pressed_ == id;
        // No bordered pill: only a quiet tinted background for the active mode.
        if (active) {
            ctx.FillRoundRect(r, 6.0f, Token(hot ? wui::Token::ControlFillHover
                                                 : wui::Token::ControlFill));
        } else if (hot) {
            ctx.FillRoundRect(r, 6.0f, Token(wui::Token::ControlFill));
        }
        const wui::Color ink = active ? Token(wui::Token::TextPrimary)
                                      : Token(wui::Token::TextSecondary);
        const float ix = r.x + 11.0f;
        const float iy = r.y + (r.h - 12.0f) * 0.5f;
        if (splitIcon) {
            ctx.StrokeRect(wui::Rect{ix, iy, 14, 12}, ink, 1.2f, 1.5f);
            ctx.DrawLine(wui::Point{ix + 7, iy + 1}, wui::Point{ix + 7, iy + 11}, ink, 1.2f);
        } else {
            ctx.StrokeRect(wui::Rect{ix, iy + 1, 11, 11}, ink, 1.2f, 1.5f);
            ctx.DrawLine(wui::Point{ix + 3, iy + 9}, wui::Point{ix + 11, iy + 1}, ink, 1.4f);
        }
        ctx.DrawText(label, wui::Rect{ix + 19, r.y, r.w - 24, r.h}, ink,
                     12.5f, active ? wui::WeightSemiBold : wui::WeightNormal,
                     wui::TextAlign::Center, kUi);
    };
    modeButton(20, irX, L"即时", state_->mode == Mode::Preview, false);
    modeButton(21, splitX, L"分屏", state_->mode == Mode::Split, true);

    // Draw window glyphs as geometry: text glyphs have different optical sizes.
    auto winButton = [&](int id, float x, bool danger = false) {
        const bool hot = hover_ == id || pressed_ == id;
        const wui::Rect r{b.x + x, b.y, kWinButtonW, b.h};
        if (hot) {
            ctx.FillRect(r, danger ? Fixed(0.85f, 0.25f, 0.27f)
                                   : Token(wui::Token::ControlFillHover));
        }
        const wui::Color glyph = Token(wui::Token::TextPrimary);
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
        {390, 68, L"表格 ▾", Command::RowAbove},
        {470, 56, ThemeShortName(state_->theme), Command::Theme},
        {540, 56, L"帮助", Command::Help},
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
    if (cmd == Command::RowAbove && OnMenu) {
        OnMenu(4, wui::Point{Bounds().x + buttons[static_cast<size_t>(pressed_)].x,
                             Bounds().Bottom()});
        pressed_ = -1;
        return;
    }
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
    ctx.DrawLine(wui::Point{b.x + 462, b.y + 9}, wui::Point{b.x + 462, b.Bottom() - 9},
                 Token(wui::Token::CardBorder), 1.0f);
}

// ===========================================================================
// SourceEditorWidget
// ===========================================================================
SourceEditorWidget::SourceEditorWidget(std::shared_ptr<AppState> state)
    : state_(std::move(state)) {}

float SourceEditorWidget::LineY(size_t line) const {
    return Bounds().y + line * AppState::kLineHeight - state_->sourceScroll;
}

size_t SourceEditorWidget::LineAt(float y) const {
    const float local = y - Bounds().y + state_->sourceScroll;
    if (local <= 0) return 0;
    return std::min<size_t>(static_cast<size_t>(local / AppState::kLineHeight),
                            state_->buffer.LineCount() - 1);
}

std::pair<size_t, float> SourceEditorWidget::CharAt(size_t line, float x,
                                                    const wui::ThemePalette& palette) const {
    (void)palette;
    const std::string bytes = state_->buffer.Line(line);
    const size_t base = state_->buffer.LineStart(line);
    float cx = Bounds().x + 56;
    size_t off = base;
    size_t i = 0;
    wchar_t ch = 0;
    while (NextUtf8(bytes, i, ch)) {
        const float w = MeasureText(std::wstring(1, ch), kMonoSize, wui::WeightNormal, kMono);
        if (x < cx + w * 0.5f) return {off, cx};
        cx += w;
        off = base + i;
    }
    return {off, cx};
}

float SourceEditorWidget::CaretX(size_t offset, const wui::ThemePalette& palette) const {
    (void)palette;
    const size_t line = std::min(state_->buffer.LineOf(offset), state_->buffer.LineCount() - 1);
    const std::string bytes = state_->buffer.Line(line);
    const size_t base = state_->buffer.LineStart(line);
    float x = Bounds().x + 56;
    size_t i = 0;
    wchar_t ch = 0;
    while (base + i < offset && NextUtf8(bytes, i, ch)) {
        x += MeasureText(std::wstring(1, ch), kMonoSize, wui::WeightNormal, kMono);
    }
    return x;
}

void SourceEditorWidget::MoveCaretTo(size_t offset, bool extend) {
    if (extend && state_->selAnchor == static_cast<size_t>(-1)) {
        state_->selAnchor = state_->caret;
    } else if (!extend) {
        state_->selAnchor = static_cast<size_t>(-1);
    }
    state_->caret = std::min(offset, state_->buffer.Size());
    state_->caretColumn = -1;
}

void SourceEditorWidget::SelectAll() {
    state_->selAnchor = 0;
    state_->caret = state_->buffer.Size();
}

void SourceEditorWidget::InsertText(const std::string& utf8) {
    size_t from = state_->caret, to = state_->caret;
    if (state_->selAnchor != static_cast<size_t>(-1)) {
        from = std::min(from, state_->selAnchor);
        to = std::max(to, state_->selAnchor);
    }
    state_->EditAt(from, to - from, utf8);
}

float SourceEditorWidget::ContentHeight() const {
    return static_cast<float>(state_->buffer.LineCount()) * AppState::kLineHeight;
}

void SourceEditorWidget::ApplyScroll(float value) {
    const float max = std::max(0.0f, ContentHeight() - Bounds().h);
    state_->sourceScroll = std::clamp(value, 0.0f, max);
    if (state_->mode == Mode::Split && state_->scrollSync) {
        const float previewMax = std::max(0.0f, state_->rows.Total() + kPreviewTopPad - Bounds().h);
        if (max > 0.0f && previewMax > 0.0f) {
            state_->previewScroll = state_->sourceScroll / max * previewMax;
        }
    }
}

void SourceEditorWidget::RevealCaret() {
    const size_t line = state_->buffer.LineOf(std::min(state_->caret, state_->buffer.Size()));
    const float y = static_cast<float>(line) * AppState::kLineHeight;
    const float top = state_->sourceScroll;
    const float bottom = top + Bounds().h;
    const float margin = AppState::kLineHeight * 2.0f;
    if (y < top + margin) {
        ApplyScroll(y - margin);
    } else if (y + AppState::kLineHeight > bottom - margin) {
        ApplyScroll(y + AppState::kLineHeight - Bounds().h + margin);
    }
    Invalidate(wui::AffectsRender);
}

void SourceEditorWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::AppBackground));
    ctx.FillRect(wui::Rect{b.x, b.y, 48, b.h}, Token(wui::Token::CardBackground));
    ctx.DrawLine(wui::Point{b.x + 48, b.y}, wui::Point{b.x + 48, b.Bottom()},
                 Token(wui::Token::CardBorder), 1.0f);

    ctx.PushClip(wui::Rect{b.x + 48, b.y, b.w - 48 - kScrollbarW, b.h});
    const size_t first = LineAt(b.y);
    const size_t last = std::min<size_t>(LineAt(b.Bottom()) + 1, state_->buffer.LineCount());

    const size_t selA = state_->selAnchor;
    const size_t selB = state_->caret;
    const size_t selFrom = selA == static_cast<size_t>(-1) ? 0 : std::min(selA, selB);
    const size_t selTo = selA == static_cast<size_t>(-1) ? 0 : std::max(selA, selB);

    for (size_t line = first; line < last; ++line) {
        const float y = LineY(line);
        if (y > b.Bottom() || y + AppState::kLineHeight < b.y) continue;
        std::wstring number = std::to_wstring(line + 1);
        ctx.DrawText(number, wui::Rect{b.x, y, 42, AppState::kLineHeight},
                     Token(wui::Token::TextDisabled), 11.5f, wui::WeightNormal,
                     wui::TextAlign::Right, kMono);

        const std::string bytes = state_->buffer.Line(line);
        const size_t base = state_->buffer.LineStart(line);
        // One decode yields both the wide text and a wide->byte map, so token
        // indices (wide) and selection offsets (bytes) stay consistent for CJK.
        std::wstring wide;
        std::vector<size_t> byteAt;
        {
            size_t i = 0;
            wchar_t ch = 0;
            while (NextUtf8(bytes, i, ch)) {
                const size_t width = ch < 0x80 ? 1 : (ch < 0x800 ? 2 : (ch < 0x10000 ? 3 : 4));
                byteAt.push_back(i - width);
                wide.push_back(ch);
            }
            byteAt.push_back(bytes.size());
        }
        const Block* blk = state_->doc.BlockForLine(line);
        Lang lang = Lang::None;
        if (blk && blk->kind == BlockKind::Code) lang = LangFromString(blk->language);
        bool inComment = false;
        const auto tokens = HighlightLine(wide, lang, inComment);

        float x = b.x + 56;
        auto drawSpan = [&](size_t a, size_t z, TokKind kind) {
            if (z <= a || a >= wide.size()) return;
            z = std::min(z, wide.size());
            const std::wstring text = wide.substr(a, z - a);
            const float w = MeasureText(text, kMonoSize, wui::WeightNormal, kMono);
            if (selA != static_cast<size_t>(-1)) {
                float cx = x;
                for (size_t w2 = a; w2 < z; ++w2) {
                    const size_t abs = base + byteAt[w2];
                    const float cw = MeasureText(std::wstring(1, wide[w2]), kMonoSize,
                                             wui::WeightNormal, kMono);
                    if (abs >= selFrom && abs < selTo) {
                        ctx.FillRect(wui::Rect{cx, y, cw, AppState::kLineHeight},
                                     Token(wui::Token::Selection));
                    }
                    cx += cw;
                }
            }
            ctx.DrawText(text, wui::Rect{x, y, w, AppState::kLineHeight},
                         SyntaxColor(kind, state_->theme), kMonoSize, wui::WeightNormal,
                         wui::TextAlign::Left, kMono);
            x += w;
        };
        size_t cursor = 0;
        for (const auto& t : tokens) {
            drawSpan(cursor, t.start, TokKind::Plain);
            drawSpan(t.start, t.start + t.len, t.kind);
            cursor = t.start + t.len;
        }
        drawSpan(cursor, wide.size(), TokKind::Plain);

        if (state_->caret >= base && state_->caret <= base + bytes.size()) {
            const float cx = CaretX(state_->caret, palette);
            ctx.FillRect(wui::Rect{cx, y, 1.6f, AppState::kLineHeight},
                         Token(wui::Token::TextPrimary));
        }
    }
    ctx.PopClip();
    PaintScrollbar(ctx, b, state_->sourceScroll, ContentHeight(), scrolling_);
}

void SourceEditorWidget::OnPointerDown(const wui::Point& p) {
    if (InScrollbar(Bounds(), p)) {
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
    const size_t line = LineAt(p.y);
    const bool extend = false;
    const auto [off, x] = CharAt(line, p.x, wui::ThemePalette{});
    (void)x;
    MoveCaretTo(off, extend);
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
    const size_t line = LineAt(p.y);
    const auto [off, x] = CharAt(line, p.x, wui::ThemePalette{});
    (void)x;
    const size_t before = state_->caret;
    MoveCaretTo(off, true);
    if (state_->caret != before) Invalidate(wui::AffectsRender);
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
    const size_t caret = state_->caret;

    if (ctrl) {
        if (vk == 'A') { SelectAll(); return true; }
        if (vk == 'Z') { state_->Undo(); return true; }
        if (vk == 'Y') { state_->Redo(); return true; }
        if (vk == 'C' || vk == 'X') {
            if (state_->selAnchor != static_cast<size_t>(-1)) {
                const size_t a = std::min(caret, state_->selAnchor);
                const size_t b = std::max(caret, state_->selAnchor);
                const std::wstring text = Widen(state_->buffer.Slice(a, b - a));
                if (auto* cb = wui::ClipboardSystem::Get()) cb->SetText(text);
                if (vk == 'X') state_->EditAt(a, b - a, "");
            }
            return true;
        }
        if (vk == 'V') {
            if (auto* cb = wui::ClipboardSystem::Get()) {
                const std::wstring text = cb->GetText();
                if (!text.empty()) InsertText(wui::WideToUtf8(text));
            }
            return true;
        }
        return false; // file accelerators belong to the host
    }

    if (vk == wui::KeyLeft || vk == wui::KeyRight) {
        size_t i = caret;
        if (vk == wui::KeyLeft && i > 0) {
            --i;
            while (i > 0 && (static_cast<unsigned char>(state_->buffer.At(i)) & 0xC0) == 0x80) --i;
        } else if (vk == wui::KeyRight && i < state_->buffer.Size()) {
            ++i;
            while (i < state_->buffer.Size() &&
                   (static_cast<unsigned char>(state_->buffer.At(i)) & 0xC0) == 0x80) ++i;
        }
        MoveCaretTo(i, shift);
        return true;
    }
    if (vk == wui::KeyHome || vk == wui::KeyEnd) {
        const size_t line = state_->buffer.LineOf(caret);
        const size_t target = vk == wui::KeyHome ? state_->buffer.LineStart(line)
                                                 : state_->buffer.LineEnd(line);
        MoveCaretTo(target, shift);
        return true;
    }
    if (vk == wui::KeyUp || vk == wui::KeyDown) {
        size_t line = state_->buffer.LineOf(caret);
        const size_t col = caret - state_->buffer.LineStart(line);
        const int delta = vk == wui::KeyUp ? -1 : 1;
        const long long next = static_cast<long long>(line) + delta;
        if (next >= 0 && next < static_cast<long long>(state_->buffer.LineCount())) {
            line = static_cast<size_t>(next);
            const size_t a = state_->buffer.LineStart(line);
            const size_t e = state_->buffer.LineEnd(line);
            MoveCaretTo(std::min(a + col, e), shift);
        }
        return true;
    }
    if (vk == wui::KeyPageUp || vk == wui::KeyPageDown) {
        const float page = Bounds().h / AppState::kLineHeight * 0.9f;
        const size_t lines = static_cast<size_t>(page);
        const size_t line = state_->buffer.LineOf(caret);
        const long long next = static_cast<long long>(line) +
            (vk == wui::KeyPageUp ? -static_cast<long long>(lines) : static_cast<long long>(lines));
        if (next >= 0 && next < static_cast<long long>(state_->buffer.LineCount())) {
            const size_t a = state_->buffer.LineStart(static_cast<size_t>(next));
            MoveCaretTo(a, shift);
        }
        return true;
    }
    if (vk == wui::KeyBack || vk == wui::KeyDelete) {
        size_t a = caret, b = caret;
        if (state_->selAnchor != static_cast<size_t>(-1)) {
            a = std::min(caret, state_->selAnchor);
            b = std::max(caret, state_->selAnchor);
        } else if (vk == wui::KeyBack && a > 0) {
            --a;
        } else if (vk == wui::KeyDelete && b < state_->buffer.Size()) {
            ++b;
        }
        if (b > a) state_->EditAt(a, b - a, "");
        return true;
    }
    if (vk == wui::KeyReturn) { InsertText("\n"); return true; }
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

void SourceEditorWidget::SetComposition(const std::wstring& text) { composition_ = text; }
void SourceEditorWidget::CommitComposition(const std::wstring& text) {
    composition_.clear();
    if (!text.empty()) InsertText(wui::WideToUtf8(text));
}
void SourceEditorWidget::CancelComposition() { composition_.clear(); }

wui::CompositionCaret SourceEditorWidget::ImeCaret() const {
    const wui::ThemePalette palette{};
    return {CaretX(state_->caret, palette) - Bounds().x,
            LineY(state_->buffer.LineOf(state_->caret)) - Bounds().y,
            AppState::kLineHeight};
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
    imageCache_[key] = bitmap;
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
    if (state_->mode != Mode::Preview) return available - 36.0f;
    const float column = std::max(120.0f, std::min(kA4ContentW, available - 96.0f));
    return column - 36.0f;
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
    const size_t end = state_->buffer.LineEnd(hit->line);
    const size_t start = std::min(hit->contentStart, end);
    const float target = p.x - hit->textLeft;
    if (target <= 0.0f) return start;
    const std::string line = state_->buffer.Slice(start, end - start);
    std::wstring prefix;
    size_t i = 0;
    wchar_t ch = 0;
    while (i < line.size() && NextUtf8(line, i, ch)) {
        const size_t before = i;
        prefix.push_back(ch);
        if (MeasureText(prefix, hit->fontSize, hit->weight, kUi) > target) {
            return start + before;
        }
    }
    return end;
}

size_t PreviewWidget::TableSourceLine(const Hot& cell) const {
    if (cell.block >= state_->doc.blocks.size()) return static_cast<size_t>(-1);
    const Block& block = state_->doc.blocks[cell.block];
    if (block.kind != BlockKind::Table) return static_cast<size_t>(-1);
    const size_t line = cell.row == 0 ? block.lineBegin : block.lineBegin + 1 + cell.row;
    if (line >= block.lineEnd || line >= state_->buffer.LineCount()) return block.lineBegin;
    return line;
}

size_t PreviewWidget::TableCellCaret(const Hot& cell, const wui::Point& p) const {
    const size_t line = TableSourceLine(cell);
    if (line == static_cast<size_t>(-1)) return CaretFromPoint(p);
    const size_t lineStart = state_->buffer.LineStart(line);
    const std::string source = state_->buffer.Line(line);
    const auto spans = TableCellSpans(source);
    if (spans.empty()) return lineStart;
    const size_t col = std::min(cell.col, spans.size() - 1);
    const float left = table_.colX.size() < 2
        ? TextLeft() + kTableCellPadX
        : table_.colX[std::min(col, table_.colX.size() - 2)] + kTableCellPadX;
    return lineStart + TableCaretInSpan(source, spans[col], p.x - left);
}

void PreviewWidget::AddTableEditRows(const Block& block, float fallbackY, float fallbackHeight) {
    const size_t blockIndex = static_cast<size_t>(&block - state_->doc.blocks.data());
    if (table_.block != blockIndex || table_.rowY.empty()) {
        EditRow e;
        e.line = block.lineBegin;
        e.top = fallbackY;
        e.height = fallbackHeight;
        e.fontSize = kBodySize;
        e.weight = wui::WeightNormal;
        e.textLeft = TextLeft();
        e.contentStart = block.contentStart;
        editRows_.push_back(e);
        return;
    }
    for (size_t visual = 0; visual <= table_.rows; ++visual) {
        const size_t line = visual == 0 ? block.lineBegin : block.lineBegin + 1 + visual;
        if (line >= block.lineEnd || line >= state_->buffer.LineCount()) continue;
        EditRow e;
        e.line = line;
        e.top = table_.rowY[visual];
        e.height = kTableRowH;
        e.fontSize = kTableCellSize;
        e.weight = visual == 0 ? wui::WeightSemiBold : wui::WeightNormal;
        e.textLeft = table_.colX.empty()
            ? TextLeft() + kTableCellPadX
            : table_.colX[0] + kTableCellPadX;
        e.contentStart = state_->buffer.LineStart(line);
        const auto spans = TableCellSpans(state_->buffer.Line(line));
        if (!spans.empty()) e.contentStart += spans[0].contentBegin;
        editRows_.push_back(e);
    }
}

void PreviewWidget::SyncCaretView() {
    const size_t line = state_->buffer.LineOf(std::min(state_->caret, state_->buffer.Size()));
    const Block* block = state_->doc.BlockForLine(line);
    if (block && block->kind == BlockKind::Table) {
        const size_t blockIndex = static_cast<size_t>(block - state_->doc.blocks.data());
        if (table_.block == blockIndex && table_.rowY.size() > 1 && table_.colX.size() >= 2) {
            const size_t visual = line == block->lineBegin
                ? 0 : line - block->lineBegin - 1;
            if (visual < table_.rowY.size()) {
                const size_t lineStart = state_->buffer.LineStart(line);
                const std::string source = state_->buffer.Line(line);
                const auto spans = TableCellSpans(source);
                const size_t col = TableSpanForOffset(
                    spans, state_->caret >= lineStart ? state_->caret - lineStart : 0);
                const size_t cellCol = std::min(col, table_.colX.size() - 2);
                std::wstring prefix;
                if (col < spans.size() && state_->caret >= lineStart + spans[col].contentBegin) {
                    const size_t from = lineStart + spans[col].contentBegin;
                    prefix = Widen(state_->buffer.Slice(from, std::min(state_->caret, state_->buffer.Size()) - from));
                }
                caretX_ = table_.colX[cellCol] + kTableCellPadX +
                          MeasureText(prefix, kTableCellSize, wui::WeightNormal, kUi);
                caretY_ = table_.rowY[visual] + (kTableRowH - 20.0f) * 0.5f;
                return;
            }
        }
    }
    const EditRow* row = nullptr;
    for (const auto& candidate : editRows_) {
        if (candidate.line == line) { row = &candidate; break; }
    }
    const size_t start = row ? std::min(row->contentStart, state_->caret)
                             : state_->buffer.LineStart(line);
    const size_t end = std::max(start, std::min(state_->caret, state_->buffer.LineEnd(line)));
    const std::wstring prefix = Widen(state_->buffer.Slice(start, end - start));
    const float fontSize = row ? row->fontSize : kBodySize;
    const int weight = row ? row->weight : wui::WeightNormal;
    const float textLeft = row ? row->textLeft : TextLeft();
    caretX_ = textLeft + MeasureText(prefix, fontSize, weight, kUi);
    caretY_ = row ? row->top + 2.0f
                  : Bounds().y + kPreviewTopPad + state_->rows.Prefix(line) -
                    state_->previewScroll + 2.0f;
}

float PreviewWidget::ContentHeight() const {
    return state_->rows.Total() + kPreviewTopPad;
}

void PreviewWidget::ApplyScroll(float value) {
    const float max = std::max(0.0f, ContentHeight() - Bounds().h);
    state_->previewScroll = std::clamp(value, 0.0f, max);
    if (state_->mode == Mode::Split && state_->scrollSync) {
        const float srcMax = std::max(0.0f,
            static_cast<float>(state_->buffer.LineCount()) * AppState::kLineHeight - Bounds().h);
        if (max > 0.0f && srcMax > 0.0f) {
            state_->sourceScroll = state_->previewScroll / max * srcMax;
        }
    }
}

PreviewWidget::Hot PreviewWidget::HitHelper(float x, float y) const {
    for (const auto& h : hots_) {
        if (h.rect.Contains(wui::Point{x, y})) return h;
    }
    return {};
}

PreviewWidget::Hot PreviewWidget::TableCellAt(float x, float y) const {
    Hot h{};
    if (table_.block == static_cast<size_t>(-1) || !table_.rect.Contains(wui::Point{x, y})) {
        return h;
    }
    h.block = table_.block;
    const float row = (y - table_.rect.y) / kTableRowH;
    h.row = row <= 0.0f ? 0
                        : std::min(static_cast<size_t>(row), table_.rows);
    for (size_t c = 0; c + 1 < table_.colX.size(); ++c) {
        if (x >= table_.colX[c] && x < table_.colX[c + 1]) { h.col = c; break; }
    }
    return h;
}

void PreviewWidget::OnPointerDown(const wui::Point& p) {
    if (InScrollbar(Bounds(), p)) {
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
    const Hot button = HitHelper(p.x, p.y);
    if (button.button != 0) {
        if (button.block == static_cast<size_t>(-1)) return;
        state_->tableBlock = button.block;
        state_->tableRow = button.row == 0 ? 0 : button.row - 1;
        state_->tableCol = button.col;
        if (state_->OnCommand) {
            switch (button.button) {
                case 1: state_->OnCommand(Command::RowAbove); break;
                case 2: state_->OnCommand(Command::RowDelete); break;
                case 3: state_->OnCommand(Command::ColLeft); break;
                case 4: state_->OnCommand(Command::ColDelete); break;
            }
        }
        Invalidate(wui::AffectsRender);
        return;
    }
    const Hot cell = TableCellAt(p.x, p.y);
    if (cell.block != static_cast<size_t>(-1)) {
        state_->tableBlock = cell.block;
        state_->tableRow = cell.row == 0 ? 0 : cell.row - 1;
        state_->tableCol = cell.col;
        if (state_->mode == Mode::Preview) {
            state_->caret = TableCellCaret(cell, p);
            state_->selAnchor = static_cast<size_t>(-1);
            SyncCaretView();
        }
        Invalidate(wui::AffectsRender);
        return;
    }
    if (state_->mode == Mode::Preview && p.x >= TextLeft() &&
        p.x <= TextLeft() + TextWidth()) {
        state_->caret = CaretFromPoint(p);
        state_->selAnchor = static_cast<size_t>(-1);
        SyncCaretView();
        Invalidate(wui::AffectsRender);
    }
}

void PreviewWidget::OnPointerUp(const wui::Point& p) {
    (void)p;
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
    Hot h = HitHelper(p.x, p.y);
    if (h.button == 0) h = TableCellAt(p.x, p.y);
    if (h.button != hover_.button || h.row != hover_.row || h.col != hover_.col ||
        h.block != hover_.block) {
        hover_ = h;
        Invalidate(wui::AffectsRender);
    }
}

bool PreviewWidget::OnPointerWheel(float deltaLines) {
    ApplyScroll(state_->previewScroll - deltaLines * 36.0f);
    Invalidate(wui::AffectsRender);
    return true;
}

bool PreviewWidget::OnKeyDown(int vk, int modifiers) {
    if (state_->mode != Mode::Preview) {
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
    if (vk == wui::KeyBack && state_->caret > 0) {
        const size_t prev = state_->buffer.PrevCodePoint(state_->caret);
        return commit(prev, state_->caret - prev, "");
    }
    if (vk == wui::KeyDelete && state_->caret < state_->buffer.Size()) {
        const size_t next = state_->buffer.NextCodePoint(state_->caret);
        return commit(state_->caret, next - state_->caret, "");
    }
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
        state_->caret = state_->buffer.Size();
        state_->selAnchor = 0;
        Invalidate(wui::AffectsRender);
        return true;
    }
    return false;
}

bool PreviewWidget::OnChar(wchar_t ch) {
    if (state_->mode != Mode::Preview || !Focused()) return false;
    if (ch < 0x20 || !composition_.empty()) return false;
    const std::string utf8 = wui::WideToUtf8(std::wstring(1, ch));
    state_->EditAt(state_->caret, 0, utf8);
    state_->selAnchor = static_cast<size_t>(-1);
    SyncCaretView();
    Invalidate(wui::AffectsRender);
    return true;
}

wui::CompositionCaret PreviewWidget::ImeCaret() const {
    return {caretX_, caretY_, 22.0f};
}

void PreviewWidget::SetComposition(const std::wstring& text) {
    composition_ = text;
    Invalidate(wui::AffectsRender);
}

void PreviewWidget::CommitComposition(const std::wstring& text) {
    composition_.clear();
    if (state_->mode != Mode::Preview || text.empty()) return;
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

float PreviewWidget::PaintBlock(wui::PaintCtx& ctx, const wui::ThemePalette& palette,
                                const Block& block, float y, float width) {
    (void)palette;
    const Theme theme = state_->theme;
    const float left = TextLeft();
    const float avail = std::max(120.0f, width - (left - Bounds().x) * 2.0f);
    const wui::Rect area{left, y, avail, 4000};
    const std::string source = state_->buffer.Slice(block.contentStart,
        std::max<size_t>(block.end > block.contentStart ? block.end - block.contentStart : 0, 0));

    switch (block.kind) {
        case BlockKind::HorizontalRule: {
            ctx.DrawLine(wui::Point{left, y + 11}, wui::Point{left + avail, y + 11},
                         Token(wui::Token::CardBorder), 1.0f);
            return 24.0f;
        }
        case BlockKind::Heading: {
            // Setext headings keep the underline line in their byte span; it is a
            // marker, not part of the visible title.
            std::wstring heading = Widen(source);
            const size_t newline = heading.find_first_of(L"\r\n");
            if (newline != std::wstring::npos) heading.erase(newline);
            const float size = std::max<float>(20.0f, 30.0f - 2.0f * block.level);
            const float lineH = UiLineHeight(size) + 4.0f;
            const auto lines = WrapHeading(heading, size, avail);
            float ly = y + 2.0f;
            for (const auto& line : lines) {
                ctx.DrawText(line, wui::Rect{left, ly, avail, lineH + 2.0f},
                             Token(wui::Token::TextPrimary), size,
                             wui::WeightBold, wui::TextAlign::Left, kUi);
                ly += lineH;
            }
            return ly - y + 12.0f;
        }
        case BlockKind::Code: {
            size_t first = block.lineBegin + 1;
            size_t last = block.lineEnd;
            if (last > first) {
                const std::string fence = state_->buffer.Line(last - 1);
                const std::string t = source.substr(0, 3);
                if (fence.find("```") == 0 || fence.find("~~~") == 0) --last;
                (void)t;
            }
            const size_t lines = last > first ? last - first : 0;
            if (block.language == "mermaid") {
                std::string code;
                for (size_t i = first; i < last; ++i) {
                    code += state_->buffer.Line(i);
                    code += '\n';
                }
                MermaidGraph graph = ParseMermaid(code);
                if (graph.valid) {
                    const auto measure = [](const std::wstring& text, float fontSize) {
                        return MeasureText(text, fontSize, wui::WeightNormal, kUi);
                    };
                    LayoutMermaid(graph, avail - 16.0f, measure);
                    // Previewing Diagram Design's own light skin; theme mapping
                    // can be restored by switching this to theme Tokens later.
                    const MermaidStyle style = DiagramDesignLightStyle();
                    const wui::Rect box{left - 8.0f, y, avail + 16.0f, graph.height + 20.0f};
                    return PaintMermaid(ctx, graph, box, style) + 8.0f;
                }
            }
            const float h = 18.0f * static_cast<float>(std::max<size_t>(1, lines)) + 30.0f;
            ctx.FillRoundRect(wui::Rect{left - 8.0f, y, avail + 16.0f, h}, 6.0f,
                              CodeBlockBackground(theme));
            if (!block.language.empty()) {
                ctx.DrawText(Widen(block.language),
                             wui::Rect{left, y + 2, avail, 18},
                             Token(wui::Token::TextDisabled), 10.5f, wui::WeightNormal,
                             wui::TextAlign::Right, kMono);
            }
            bool inComment = false;
            const Lang lang = LangFromString(block.language);
            for (size_t i = 0; i < lines; ++i) {
                const std::string line = state_->buffer.Line(first + i);
                const std::wstring wide = Widen(line);
                const auto toks = HighlightLine(wide, lang, inComment);
                float x = left + 4.0f;
                const float ly = y + 16 + i * 18.0f;
                size_t cursor = 0;
                auto span = [&](size_t a, size_t z, TokKind kind) {
                    if (z <= a) return;
                    const std::wstring text = wide.substr(a, z - a);
                    const float w = MeasureText(text, kMonoSize, wui::WeightNormal, kMono);
                    ctx.DrawText(text, wui::Rect{x, ly, w, 18},
                                 SyntaxColor(kind, theme), kMonoSize, wui::WeightNormal,
                                 wui::TextAlign::Left, kMono);
                    x += w;
                };
                for (const auto& t : toks) {
                    span(cursor, t.start, TokKind::Plain);
                    span(t.start, t.start + t.len, t.kind);
                    cursor = t.start + t.len;
                }
                span(cursor, wide.size(), TokKind::Plain);
            }
            return h + 8.0f;
        }
        case BlockKind::Math: {
            std::wstring expr = Widen(source);
            const size_t close = expr.find(L"$$");
            if (close != std::wstring::npos) expr.erase(close);
            for (wchar_t& c : expr) {
                if (c == L'\n' || c == L'\r') c = L' ';
            }
            const size_t lines = std::max<size_t>(1, block.lineEnd - block.lineBegin);
            const float h = 54.0f + 22.0f * static_cast<float>(lines - 1);
            PaintMath(ctx, expr, wui::Rect{left, y, avail, h - 8.0f},
                      Token(wui::Token::TextPrimary), 16.0f, true);
            return h;
        }
        case BlockKind::Table: {
            const TableData table = ParseTable(state_->buffer.Slice(block.start,
                block.end - block.start));
            if (table.header.empty()) return 24.0f;
            const size_t cols = table.header.size();
            std::vector<float> widths(cols, 0.0f);
            const float even = avail / static_cast<float>(cols);
            for (size_t c = 0; c < cols; ++c) {
                widths[c] = MeasureText(table.header[c], kTableCellSize,
                                        wui::WeightSemiBold, kUi) + kTableCellPadX * 2.0f;
                for (const auto& row : table.rows) {
                    if (c < row.size()) {
                        widths[c] = std::max(widths[c],
                            MeasureText(row[c], kTableCellSize, wui::WeightNormal, kUi)
                                + kTableCellPadX * 2.0f);
                    }
                }
                widths[c] = std::max(widths[c], even);
            }
            float total = 0;
            for (float w : widths) total += w;
            const float scale = total > avail ? avail / total : 1.0f;
            std::vector<float> colX(cols + 1);
            colX[0] = left;
            for (size_t c = 0; c < cols; ++c) colX[c + 1] = colX[c] + widths[c] * scale;

            table_ = {};
            table_.block = static_cast<size_t>(&block - state_->doc.blocks.data());
            table_.cols = cols;
            table_.rows = table.rows.size();
            table_.colX = colX;
            table_.rect = wui::Rect{left, y, colX[cols] - left,
                                    kTableRowH * static_cast<float>(table.rows.size() + 1)};
            table_.rowY.clear();
            for (size_t r = 0; r <= table.rows.size(); ++r) {
                table_.rowY.push_back(y + kTableRowH * static_cast<float>(r));
            }
            for (size_t c = 0; c <= cols; ++c) {
                ctx.DrawLine(wui::Point{colX[c], y}, wui::Point{colX[c], y + table_.rect.h},
                             Token(wui::Token::CardBorder), 1.0f);
            }
            auto rowRect = [&](size_t r) {
                return wui::Rect{left, y + kTableRowH * static_cast<float>(r),
                                 colX[cols] - left, kTableRowH};
            };
            ctx.FillRect(rowRect(0), Token(wui::Token::ControlFill));
            for (size_t c = 0; c < cols; ++c) {
                ctx.DrawText(table.header[c],
                             wui::Rect{colX[c] + kTableCellPadX, y,
                                       colX[c + 1] - colX[c] - kTableCellPadX * 2.0f, kTableRowH},
                             Token(wui::Token::TextPrimary), kTableCellSize,
                             wui::WeightSemiBold, wui::TextAlign::Center, kUi);
            }
            for (size_t r = 0; r < table.rows.size(); ++r) {
                const wui::Rect rr = rowRect(r + 1);
                if (hover_.block == table_.block && hover_.row == r + 1) {
                    ctx.FillRect(rr, Token(wui::Token::ControlFillHover));
                }
                ctx.DrawLine(wui::Point{left, rr.Bottom()}, wui::Point{colX[cols], rr.Bottom()},
                             Token(wui::Token::CardBorder), 1.0f);
                for (size_t c = 0; c < cols && c < table.rows[r].size(); ++c) {
                    wui::TextAlign align = wui::TextAlign::Left;
                    if (c < table.align.size()) {
                        if (table.align[c] == 0) align = wui::TextAlign::Center;
                        if (table.align[c] == 1) align = wui::TextAlign::Right;
                    }
                    ctx.DrawText(table.rows[r][c],
                                 wui::Rect{colX[c] + kTableCellPadX, rr.y,
                                           colX[c + 1] - colX[c] - kTableCellPadX * 2.0f, kTableRowH},
                                 Token(wui::Token::TextPrimary), kTableCellSize,
                                 wui::WeightNormal, align, kUi);
                }
            }
            // Helper buttons, only on the hovered row / column.
            hots_.clear();
            if (hover_.block == table_.block && hover_.row >= 1 &&
                hover_.row <= table.rows.size()) {
                const wui::Rect rr = rowRect(hover_.row);
                auto button = [&](float bx, const wchar_t* glyph, int id) {
                    const wui::Rect r{bx, rr.y + (kTableRowH - 19.0f) * 0.5f, 19, 19};
                    ctx.FillRoundRect(r, 3.0f, Token(wui::Token::Accent));
                    ctx.DrawText(glyph, r, Token(wui::Token::TextOnAccent), 12.0f,
                                 wui::WeightBold, wui::TextAlign::Center, kUi);
                    hots_.push_back({table_.block, hover_.row, hover_.col, id, r});
                };
                button(colX[cols] - 46, L"+", 1);
                button(colX[cols] - 24, L"−", 2);
            }
            if (hover_.block == table_.block && hover_.col < cols) {
                const wui::Rect r{colX[hover_.col], y + table_.rect.h - 2,
                                  colX[hover_.col + 1] - colX[hover_.col], 18};
                ctx.FillRoundRect(r, 3.0f, Token(wui::Token::Accent));
                ctx.DrawText(L"+   −", r, Token(wui::Token::TextOnAccent), 11.0f,
                             wui::WeightNormal, wui::TextAlign::Center, kUi);
                hots_.push_back({table_.block, 0, hover_.col, 3,
                                 wui::Rect{r.x, r.y, r.w * 0.5f, r.h}});
                hots_.push_back({table_.block, 0, hover_.col, 4,
                                 wui::Rect{r.x + r.w * 0.5f, r.y, r.w * 0.5f, r.h}});
            }
            return table_.rect.h + 22.0f;
        }
        case BlockKind::Quote: {
            const float indent = 14.0f * static_cast<float>(std::min(block.level, 4));
            const wui::Rect q{left + indent, y, avail - indent, 26};
            ctx.FillRect(wui::Rect{q.x, q.y, 3, q.h}, Token(wui::Token::Accent));
            float yy = y;
            const float used = LayoutSegments(ctx, source,
                wui::Rect{q.x + 12, y, q.w - 12, 4000}, yy, 22.0f, kBodySize, theme);
            return std::max<float>(used, 26.0f) + 8.0f;
        }
        case BlockKind::Bullet:
        case BlockKind::Ordered:
        case BlockKind::Task:
        case BlockKind::Paragraph:
        default: {
            const size_t first = source.find_first_not_of(" \t\r\n");
            const size_t last = source.find_last_not_of(" \t\r\n");
            const std::string trimmed = first == std::string::npos
                ? std::string{} : source.substr(first, last - first + 1);
            if (block.kind == BlockKind::Paragraph) {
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
            if (block.kind == BlockKind::Bullet || block.kind == BlockKind::Ordered ||
                block.kind == BlockKind::Task) {
                const float indent = 20.0f * static_cast<float>(std::min(block.level, 6));
                xx += indent;
                const wui::Color markerColor = Token(wui::Token::Accent);
                if (block.kind == BlockKind::Task) {
                    const wui::Rect box{xx + 4, y + 5, 13, 13};
                    ctx.StrokeRect(box, markerColor, 1.3f, 2.0f);
                    if (block.taskDone) {
                        ctx.DrawLine(wui::Point{box.x + 3, box.y + 7},
                                     wui::Point{box.x + 6, box.y + 10}, markerColor, 1.5f);
                        ctx.DrawLine(wui::Point{box.x + 6, box.y + 10},
                                     wui::Point{box.x + 11, box.y + 3}, markerColor, 1.5f);
                    }
                } else {
                    ctx.DrawText(block.kind == BlockKind::Bullet ? L"•" : L"·",
                                 wui::Rect{xx, y, 22, 22}, markerColor,
                                 13.0f, wui::WeightBold, wui::TextAlign::Center, kUi);
                }
                xx += 22;
            }
            float yy = y;
            LayoutSegments(ctx, source, wui::Rect{xx, y, left + avail - xx, 4000}, yy,
                           22.0f, kBodySize, theme);
            return std::max<float>(yy - y, 22.0f) + 6.0f;
        }
    }
}

void PreviewWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::AppBackground));
    hots_.clear();
    editRows_.clear();
    table_ = {};

    auto editRowFor = [&](size_t row, const Block* block, float y, float height) {
        EditRow e;
        e.line = row;
        e.top = y;
        e.height = height;
        e.fontSize = kBodySize;
        e.weight = wui::WeightNormal;
        e.textLeft = TextLeft();
        e.contentStart = state_->buffer.LineStart(row);
        if (block) {
            e.contentStart = block->contentStart;
            if (block->kind == BlockKind::Heading) {
                e.fontSize = std::max<float>(20.0f, 30.0f - 2.0f * block->level);
                e.weight = wui::WeightBold;
            } else if (block->kind == BlockKind::Bullet ||
                       block->kind == BlockKind::Ordered ||
                       block->kind == BlockKind::Task) {
                e.textLeft += 20.0f * static_cast<float>(std::min(block->level, 6)) + 22.0f;
            } else if (block->kind == BlockKind::Quote) {
                e.textLeft += 14.0f * static_cast<float>(std::min(block->level, 4)) + 12.0f;
            }
        }
        return e;
    };

    const auto visible = RenderedWindow(state_->rows, state_->previewScroll, b.h, 2);
    for (size_t row = visible.first; row < visible.last; ++row) {
        const float h = state_->rows.Get(row);
        if (h <= 0.0f) continue;
        float y = b.y + kPreviewTopPad - state_->previewScroll + state_->rows.Prefix(row);
        if (y > b.Bottom()) break;
        const Block* block = state_->doc.BlockForLine(row);
        if (!block) {
            editRows_.push_back(editRowFor(row, nullptr, y, h));
            const std::string line = state_->buffer.Line(row);
            ctx.DrawText(Widen(line), wui::Rect{TextLeft(), y, TextWidth(), h},
                         Token(wui::Token::TextPrimary), kBodySize, wui::WeightNormal,
                         wui::TextAlign::Left, kUi);
            continue;
        }
        // Leave a few pixels above the row so large glyph ascenders are not
        // shaved by the axis-aligned clip at the top of the viewport.
        const float clipY = std::max(y - 8.0f, b.y);
        ctx.PushClip(wui::Rect{b.x, clipY, b.w - kScrollbarW,
                               std::max(0.0f, b.Bottom() - clipY)});
        const float measured = PaintBlock(ctx, palette, *block, y, b.w - kScrollbarW);
        ctx.PopClip();
        const float rowHeight = measured > 0.0f ? measured : h;
        if (block->kind == BlockKind::Table) {
            AddTableEditRows(*block, y, rowHeight);
        } else {
            editRows_.push_back(editRowFor(row, block, y, rowHeight));
        }
        if (measured > 0 && std::abs(measured - h) > 1.0f && row < state_->rows.Count()) {
            state_->rows.Update(row, measured);
        }
    }
    if (state_->mode == Mode::Preview && Focused()) {
        SyncCaretView();
        ctx.FillRect(wui::Rect{caretX_, caretY_, 1.5f, 20.0f}, Token(wui::Token::Accent));
        if (!composition_.empty()) {
            ctx.DrawText(composition_, wui::Rect{caretX_, caretY_, 240.0f, 22.0f},
                         Token(wui::Token::TextPrimary), kBodySize, wui::WeightNormal,
                         wui::TextAlign::Left, kUi);
        }
    }
    PaintScrollbar(ctx, b, state_->previewScroll, ContentHeight(), scrolling_);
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

void StatusBarWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::CardBackground));
    ctx.DrawLine(wui::Point{b.x, b.y}, wui::Point{b.Right(), b.y},
                 Token(wui::Token::CardBorder), 1.0f);
    const size_t line = state_->buffer.LineOf(state_->caret) + 1;
    const size_t col = state_->caret - state_->buffer.LineStart(line - 1) + 1;
    const size_t chars = state_->buffer.CharCount();
    const wchar_t* mode = state_->mode == Mode::Source ? L"源码" :
                          (state_->mode == Mode::Split ? L"分栏" : L"预览");
    std::wstring left = state_->fileName + (state_->dirty ? L"  • 已修改" : L"  • 已保存");
    std::wstring right = std::wstring(mode) + L"    行 " + std::to_wstring(line) +
        L", 列 " + std::to_wstring(col) + L"    " + std::to_wstring(chars) + L" 字符    " +
        std::to_wstring(state_->parsedBlocks) + L" 块    首屏 " +
        std::to_wstring(static_cast<int>(state_->firstFrameMs)) + L" ms    解析 " +
        std::to_wstring(static_cast<int>(state_->parseMs)) + L" ms    帧 " +
        std::to_wstring(static_cast<int>(state_->frameMs)) + L" ms";
    ctx.DrawText(left, wui::Rect{b.x + 12, b.y, b.w * 0.45f, b.h},
                 Token(wui::Token::TextSecondary), 11.5f, wui::WeightNormal,
                 wui::TextAlign::Left, kUi);
    ctx.DrawText(right, wui::Rect{b.x + b.w * 0.45f, b.y, b.w * 0.55f - 12, b.h},
                 Token(wui::Token::TextSecondary), 11.5f, wui::WeightNormal,
                 wui::TextAlign::Right, kUi);
}

// ===========================================================================
// FindBarWidget
// ===========================================================================
FindBarWidget::FindBarWidget(std::shared_ptr<AppState> state) : state_(std::move(state)) {}

void FindBarWidget::CommitSearch() {
    state_->RefreshFindMatches();
    state_->findHit = 0;
    state_->FindNext(true);
    Invalidate(wui::AffectsRender);
}

void FindBarWidget::SearchNext(bool forward) {
    state_->FindNext(forward);
    Invalidate(wui::AffectsRender);
}

std::wstring& FindBarWidget::ActiveText() {
    return activeField_ == Field::Replace ? state_->replaceText : state_->findText;
}

wui::Rect FindBarWidget::FieldRect(Field field) const {
    const wui::Rect b = Bounds();
    if (field == Field::Replace) return wui::Rect{b.x + 12, b.y + 80, b.w - 24, 28};
    return wui::Rect{b.x + 12, b.y + 42, b.w - 24, 28};
}

FindBarWidget::Button FindBarWidget::Hit(const wui::Point& p) const {
    const wui::Rect b = Bounds();
    float x = b.x + 8.0f;
    for (int i = 0; i < 3; ++i) {
        if (wui::Rect{x, b.y + 5, 56.0f, 24.0f}.Contains(p))
            return static_cast<Button>(static_cast<int>(Button::TabFind) + i);
        x += 62.0f;
    }
    if (wui::Rect{b.Right() - 34, b.y + 5, 26.0f, 24.0f}.Contains(p)) return Button::Close;
    if (wui::Rect{b.Right() - 152, b.y + 5, 112.0f, 24.0f}.Contains(p)) return Button::Regex;
    if (wui::Rect{b.Right() - 100, b.y + 42, 40.0f, 28.0f}.Contains(p)) return Button::Prev;
    if (wui::Rect{b.Right() - 54, b.y + 42, 40.0f, 28.0f}.Contains(p)) return Button::Next;
    if (state_->findTab >= 1) {
        if (wui::Rect{b.x + 222, b.y + 76, 80.0f, 28.0f}.Contains(p))
            return state_->findTab == 1 ? Button::ReplaceOne : Button::AddMark;
        if (wui::Rect{b.x + 310, b.y + 76, 96.0f, 28.0f}.Contains(p))
            return state_->findTab == 1 ? Button::ReplaceAll : Button::RemoveMark;
    }
    return Button::None;
}

void FindBarWidget::OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    const wui::Rect b = Bounds();
    ctx.FillRect(b, Token(wui::Token::CardBackground));
    ctx.DrawLine(wui::Point{b.x, b.y}, wui::Point{b.Right(), b.y},
                 Token(wui::Token::CardBorder), 1.0f);

    const wchar_t* tabs[] = {L"查找", L"替换", L"标记"};
    float x = b.x + 8.0f;
    for (int i = 0; i < 3; ++i) {
        const wui::Rect r{x, b.y + 5, 56.0f, 24.0f};
        if (state_->findTab == i) {
            ctx.FillRoundRect(r, 5.0f, Token(wui::Token::Accent));
            ctx.DrawText(tabs[i], r, Token(wui::Token::TextOnAccent), 11.5f,
                         wui::WeightSemiBold, wui::TextAlign::Center, kUi);
        } else {
            ctx.DrawText(tabs[i], r, Token(wui::Token::TextSecondary), 11.5f,
                         wui::WeightNormal, wui::TextAlign::Center, kUi);
        }
        x += 62.0f;
    }

    const wui::Rect regexRect{b.Right() - 152, b.y + 5, 112.0f, 24.0f};
    ctx.FillRoundRect(regexRect, 5.0f, Token(state_->findRegex
        ? wui::Token::Accent : wui::Token::ControlFill));
    ctx.DrawText(state_->findRegex ? L".* 正则" : L"普通文本", regexRect,
                 Token(state_->findRegex ? wui::Token::TextOnAccent : wui::Token::TextSecondary),
                 11.0f, wui::WeightNormal, wui::TextAlign::Center, kUi);
    ctx.DrawText(L"✕", wui::Rect{b.Right() - 30, b.y + 5, 24, 24},
                 Token(wui::Token::TextSecondary), 12.0f, wui::WeightNormal,
                 wui::TextAlign::Center, kUi);

    const wui::Rect findRect = FieldRect(Field::Find);
    ctx.FillRoundRect(findRect, 5.0f, Token(wui::Token::ControlFill));
    const std::wstring findDisplay = state_->findText +
        (activeField_ == Field::Find ? composition_ : L"");
    ctx.DrawText(findDisplay, wui::Rect{findRect.x + 8, findRect.y, findRect.w - 16, findRect.h},
                 Token(wui::Token::TextPrimary), 12.5f, wui::WeightNormal,
                 wui::TextAlign::Left, kUi);

    if (state_->findTab >= 1) {
        const wui::Rect field = FieldRect(Field::Replace);
        ctx.FillRoundRect(field, 5.0f, Token(wui::Token::ControlFill));
        const std::wstring label = state_->findTab == 1 ? L"替换为： " : L"标记备注： ";
        ctx.DrawText(label + state_->replaceText +
                     (activeField_ == Field::Replace ? composition_ : L""),
                     wui::Rect{field.x + 8, field.y, field.w - 16, field.h},
                     Token(wui::Token::TextPrimary), 12.5f, wui::WeightNormal,
                     wui::TextAlign::Left, kUi);
    }

    const std::wstring counter = state_->findMatchCount == 0
        ? (state_->findText.empty() ? L"输入关键字开始搜索" : L"无匹配")
        : std::to_wstring(state_->findHit) + L" / " + std::to_wstring(state_->findMatchCount) +
          (state_->findMarks.empty() ? L"" : L"  标记 " + std::to_wstring(state_->findMarks.size()));
    ctx.DrawText(counter, wui::Rect{b.x + 12, b.y + 76, 210, 28},
                 Token(wui::Token::TextSecondary), 11.5f, wui::WeightNormal,
                 wui::TextAlign::Left, kUi);

    const wchar_t* nav[] = {L"上一个", L"下一个"};
    for (int i = 0; i < 2; ++i) {
        const wui::Rect r{b.Right() - 100 + i * 46, b.y + 42, 40, 28};
        ctx.FillRoundRect(r, 5.0f, Token(wui::Token::CardBackground));
        ctx.StrokeRect(r, Token(wui::Token::CardBorder), 1.0f, 5.0f);
        ctx.DrawText(nav[i], r, Token(wui::Token::TextPrimary), 11.0f,
                     wui::WeightNormal, wui::TextAlign::Center, kUi);
    }

    if (state_->findTab >= 1) {
        static const wchar_t* kReplaceLabels[] = {L"替换", L"全部替换"};
        static const wchar_t* kMarkLabels[] = {L"标记", L"取消标记"};
        const wchar_t** labels = state_->findTab == 1 ? kReplaceLabels : kMarkLabels;
        for (int i = 0; i < 2; ++i) {
            const wui::Rect r{b.x + 222 + i * 88, b.y + 76, 80, 28};
            ctx.FillRoundRect(r, 5.0f, Token(wui::Token::CardBackground));
            ctx.StrokeRect(r, Token(wui::Token::CardBorder), 1.0f, 5.0f);
            ctx.DrawText(labels[i], r, Token(wui::Token::TextPrimary), 11.0f,
                         wui::WeightNormal, wui::TextAlign::Center, kUi);
        }
    }
}

void FindBarWidget::OnPointerDown(const wui::Point& p) {
    const Button button = Hit(p);
    switch (button) {
        case Button::TabFind: state_->findTab = 0; break;
        case Button::TabReplace: state_->findTab = 1; activeField_ = Field::Find; break;
        case Button::TabMark: state_->findTab = 2; activeField_ = Field::Find; break;
        case Button::Regex:
            state_->findRegex = !state_->findRegex;
            CommitSearch();
            break;
        case Button::Prev: SearchNext(false); break;
        case Button::Next: SearchNext(true); break;
        case Button::ReplaceOne: state_->ReplaceCurrent(state_->replaceText); break;
        case Button::ReplaceAll: state_->ReplaceAll(state_->replaceText); break;
        case Button::AddMark: case Button::RemoveMark: state_->ToggleMark(); break;
        case Button::Close:
            state_->findOpen = false;
            break;
        default:
            if (FieldRect(Field::Find).Contains(p)) activeField_ = Field::Find;
            else if (state_->findTab >= 1 && FieldRect(Field::Replace).Contains(p))
                activeField_ = Field::Replace;
            break;
    }
    Invalidate(wui::AffectsRender);
}

bool FindBarWidget::OnKeyDown(int vk, int modifiers) {
    (void)modifiers;
    if (vk == wui::KeyEscape) { state_->findOpen = false; return true; }
    if (vk == wui::KeyReturn) {
        if (activeField_ == Field::Find) SearchNext(true);
        return true;
    }
    if (vk == VK_TAB) {
        activeField_ = activeField_ == Field::Find ? Field::Replace : Field::Find;
        return true;
    }
    if (vk == wui::KeyBack && !ActiveText().empty()) {
        ActiveText().pop_back();
        if (activeField_ == Field::Find) CommitSearch();
        return true;
    }
    if (vk == wui::KeyUp) { SearchNext(false); return true; }
    if (vk == wui::KeyDown) { SearchNext(true); return true; }
    return false;
}

bool FindBarWidget::OnChar(wchar_t ch) {
    if (ch < 0x20 || !composition_.empty()) return false;
    ActiveText().push_back(ch);
    if (activeField_ == Field::Find) CommitSearch();
    return true;
}

wui::CompositionCaret FindBarWidget::ImeCaret() const {
    const wui::Rect r = FieldRect(activeField_);
    const std::wstring text = activeField_ == Field::Replace
        ? state_->replaceText : state_->findText;
    const float cx = r.x + 8.0f + MeasureText(text + composition_, 12.5f,
                                              wui::WeightNormal, kUi);
    return {cx, r.y + 4.0f, r.h - 8.0f};
}

void FindBarWidget::SetComposition(const std::wstring& text) { composition_ = text; }

void FindBarWidget::CommitComposition(const std::wstring& text) {
    composition_.clear();
    if (!text.empty()) {
        ActiveText() += text;
        if (activeField_ == Field::Find) CommitSearch();
    }
}

void FindBarWidget::CancelComposition() { composition_.clear(); }

ConfirmDialog::ConfirmDialog(const std::wstring& title, const std::wstring& message,
                             const std::vector<std::wstring>& buttons, Result onResult)
    : title_(title), message_(message), buttons_(buttons), onResult_(std::move(onResult)) {}

wui::Rect ConfirmDialog::ButtonAt(size_t index) const {
    const float panelW = 460.0f;
    const float panelH = 176.0f;
    const float panelX = bounds_.x + (bounds_.w - panelW) * 0.5f;
    const float panelY = bounds_.y + (bounds_.h - panelH) * 0.5f;
    const float w = 82.0f;
    const float gap = 10.0f;
    const float total = static_cast<float>(buttons_.size()) * w +
                        (static_cast<float>(buttons_.size()) - 1.0f) * gap;
    const float x = panelX + panelW - 24.0f - total;
    const float y = panelY + panelH - 50.0f;
    return wui::Rect{x + static_cast<float>(index) * (w + gap), y, w, 32.0f};
}

int ConfirmDialog::Hit(const wui::Point& p) const {
    for (size_t i = 0; i < buttons_.size(); ++i) {
        if (ButtonAt(i).Contains(p)) return static_cast<int>(i);
    }
    return -1;
}

void ConfirmDialog::Dismiss(int result) {
    if (!active_) return;
    active_ = false;
    if (onResult_) onResult_(result);
}

bool ConfirmDialog::OnPointerDown(const wui::Point& p) {
    pressed_ = Hit(p);
    return true; // modal: swallow every press
}

void ConfirmDialog::OnPointerUp(const wui::Point& p) {
    const int down = pressed_;
    pressed_ = -1;
    const int up = Hit(p);
    if (down >= 0 && down == up) Dismiss(up);
}

void ConfirmDialog::OnPointerMove(const wui::Point& p) {
    const int next = Hit(p);
    if (next != hovered_) { hovered_ = next; }
}

bool ConfirmDialog::OnKeyDown(int vk, int modifiers) {
    (void)modifiers;
    if (vk == VK_ESCAPE) { Dismiss(static_cast<int>(buttons_.size()) - 1); return true; }
    if (vk == VK_RETURN) { Dismiss(0); return true; }
    return true; // modal: swallow all keys
}

void ConfirmDialog::Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    (void)palette;
    ctx.FillRect(bounds_, Token(wui::Token::ControlFill));
    const wui::Rect panel{bounds_.x + (bounds_.w - 460.0f) * 0.5f,
                          bounds_.y + (bounds_.h - 176.0f) * 0.5f, 460.0f, 176.0f};
    ctx.FillRoundRect(panel, 10.0f, Token(wui::Token::CardBackground));
    ctx.StrokeRect(panel, Token(wui::Token::CardBorder), 1.0f, 10.0f);
    ctx.DrawText(title_, wui::Rect{panel.x + 24, panel.y + 18, panel.w - 48, 26},
                 Token(wui::Token::TextPrimary), 15.0f, wui::WeightSemiBold,
                 wui::TextAlign::Left, kUi);
    ctx.DrawText(message_, wui::Rect{panel.x + 24, panel.y + 52, panel.w - 48, 52},
                 Token(wui::Token::TextSecondary), 12.5f, wui::WeightNormal,
                 wui::TextAlign::Left, kUi);
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const wui::Rect r = ButtonAt(i);
        const bool hover = hovered_ == static_cast<int>(i) || pressed_ == static_cast<int>(i);
        if (i == 0) {
            ctx.FillRoundRect(r, 6.0f, Token(hover ? wui::Token::TextSecondary
                                                   : wui::Token::Accent));
            ctx.DrawText(buttons_[i], r, Token(wui::Token::TextOnAccent), 12.5f,
                         wui::WeightSemiBold, wui::TextAlign::Center, kUi);
        } else {
            ctx.FillRoundRect(r, 6.0f, Token(hover ? wui::Token::ControlFill
                                                   : wui::Token::CardBackground));
            ctx.StrokeRect(r, Token(wui::Token::CardBorder), 1.0f, 6.0f);
            ctx.DrawText(buttons_[i], r, Token(wui::Token::TextPrimary), 12.5f,
                         wui::WeightNormal, wui::TextAlign::Center, kUi);
        }
    }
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

RootWidget::RootWidget(std::shared_ptr<AppState> state, std::shared_ptr<TitleBarWidget> title,
    std::shared_ptr<ToolBarWidget> tools, std::shared_ptr<SourceEditorWidget> source,
    std::shared_ptr<PreviewWidget> preview, std::shared_ptr<SplitterWidget> splitter,
    std::shared_ptr<StatusBarWidget> status, std::shared_ptr<FindBarWidget> find,
    std::shared_ptr<WelcomeWidget> welcome)
    : state_(std::move(state)), title_(std::move(title)), tools_(std::move(tools)),
      source_(std::move(source)), preview_(std::move(preview)),
      splitter_(std::move(splitter)), status_(std::move(status)), find_(std::move(find)),
      welcome_(std::move(welcome)) {
    AddChild(title_); AddChild(tools_); AddChild(source_); AddChild(splitter_);
    AddChild(preview_); AddChild(status_); AddChild(find_); AddChild(welcome_);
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
    title_->Arrange(wui::Rect{rect.x, y0, rect.w, kTitleH});
    tools_->Arrange(emptyRect); // toolbar retired; commands live in the title-bar menus
    const float findH = state_->findOpen ? 148.0f : 0.0f;
    const float contentY = y0 + kTitleH + kToolH;
    const float contentH = std::max(0.0f, rect.h - kTitleH - kToolH - kStatusH - findH);
    find_->Arrange(state_->findOpen
        ? wui::Rect{rect.x, rect.Bottom() - kStatusH - findH, rect.w, findH}
        : emptyRect);
    status_->Arrange(wui::Rect{rect.x, rect.Bottom() - kStatusH, rect.w, kStatusH});

    const float splitW = 8.0f;
    const float sourceW = std::max(1.0f, rect.w * state_->splitRatio - splitW * 0.5f);
    const wui::Rect empty{0, 0, 0, 0};
    if (state_->showWelcome) {
        welcome_->Arrange(wui::Rect{rect.x, contentY, rect.w, contentH});
        source_->Arrange(empty);
        splitter_->Arrange(empty);
        preview_->Arrange(empty);
        return;
    }
    welcome_->Arrange(empty);
    if (state_->mode == Mode::Source) {
        source_->Arrange(wui::Rect{rect.x, contentY, rect.w, contentH});
        splitter_->Arrange(empty);
        preview_->Arrange(empty);
    } else if (state_->mode == Mode::Preview) {
        source_->Arrange(empty);
        splitter_->Arrange(empty);
        preview_->Arrange(wui::Rect{rect.x, contentY, rect.w, contentH});
    } else {
        source_->Arrange(wui::Rect{rect.x, contentY, sourceW, contentH});
        splitter_->Arrange(wui::Rect{rect.x + sourceW, contentY, splitW, contentH});
        preview_->Arrange(wui::Rect{rect.x + sourceW + splitW, contentY,
                                   std::max(1.0f, rect.w - sourceW - splitW), contentH});
    }
}

bool RootWidget::IsCaptionPoint(float x, float y) const {
    if (y < 0 || y > kTitleH) return false;
    return !title_->IsInteractive(x, y);
}

} // namespace jrim

