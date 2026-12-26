// SPDX-License-Identifier: MIT
#include "SlashMenu.h"

#include <cwctype>

namespace jrim {
namespace {

const wchar_t* const kBasic = L"基础";
const wchar_t* const kCommon = L"常用";

constexpr wchar_t kUiFont[] = L"";
constexpr wchar_t kIconFont[] = L"Segoe UI";

wui::Color TokenColor(const wui::ThemePalette& palette, wui::Token t) {
    return palette.colors[static_cast<int>(t)];
}

std::wstring LowerWide(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& c : out) c = static_cast<wchar_t>(std::towlower(c));
    return out;
}

std::string LowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// Draws a crisp Jmark-style vector/glyph icon centred in `box`.
void DrawSlashIcon(wui::PaintCtx& ctx, SlashKind kind, const wui::Rect& box,
                   const wui::Color& accent, const wui::Color& secondary) {
    const float cx = box.x + box.w * 0.5f;
    const float cy = box.y + box.h * 0.5f;
    const auto centerText = [&](const wchar_t* s, float size, int weight, bool italic = false,
                                const std::wstring& fam = kIconFont) {
        ctx.DrawText(s, box, accent, size, weight, wui::TextAlign::Center, fam, italic);
    };
    switch (kind) {
        case SlashKind::Text:
            centerText(L"T", 16.0f, wui::WeightSemiBold);
            break;
        case SlashKind::Heading1:
            centerText(L"H1", 12.0f, wui::WeightBold);
            break;
        case SlashKind::Heading2:
            centerText(L"H2", 12.0f, wui::WeightBold);
            break;
        case SlashKind::Heading3:
            centerText(L"H3", 12.0f, wui::WeightBold);
            break;
        case SlashKind::OrderedList:
            for (int i = 0; i < 3; ++i) {
                const float yy = box.y + 4.0f + i * 7.0f;
                ctx.DrawText(std::to_wstring(i + 1),
                             wui::Rect{box.x - 1.0f, yy - 2.0f, 10.0f, 11.0f},
                             accent, 8.0f, wui::WeightSemiBold, wui::TextAlign::Center, kIconFont);
                ctx.FillRoundRect(wui::Rect{box.x + 9.0f, yy + 2.0f, 13.0f, 2.2f},
                                  1.0f, accent);
            }
            break;
        case SlashKind::BulletList:
            for (int i = 0; i < 3; ++i) {
                const float yy = box.y + 6.0f + i * 7.0f;
                ctx.FillEllipse(wui::Rect{box.x + 2.0f, yy - 1.5f, 3.2f, 3.2f}, accent);
                ctx.FillRoundRect(wui::Rect{box.x + 8.5f, yy - 1.0f, 13.5f, 2.2f}, 1.0f, accent);
            }
            break;
        case SlashKind::CodeBlock: {
            // Vector </> mark: chevrons plus a centre slash.
            ctx.DrawLine({cx - 2.0f, cy - 6.5f}, {cx - 7.0f, cy}, accent, 1.7f);
            ctx.DrawLine({cx - 7.0f, cy}, {cx - 2.0f, cy + 6.5f}, accent, 1.7f);
            ctx.DrawLine({cx + 2.0f, cy - 6.5f}, {cx + 7.0f, cy}, accent, 1.7f);
            ctx.DrawLine({cx + 7.0f, cy}, {cx + 2.0f, cy + 6.5f}, accent, 1.7f);
            ctx.DrawLine({cx + 2.2f, cy - 8.0f}, {cx - 2.2f, cy + 8.0f}, accent, 1.5f);
            break;
        }
        case SlashKind::Quote:
            centerText(L"“", 21.0f, wui::WeightBold, false, L"Georgia");
            break;
        case SlashKind::Divider:
            // Three-line divider glyph like the reference card.
            ctx.FillRoundRect(wui::Rect{box.x + 2.0f, cy - 1.0f, 20.0f, 2.0f}, 1.0f, accent);
            for (int d = 0; d < 2; ++d) {
                const float yy = cy + (d == 0 ? -6.0f : 6.0f);
                ctx.FillRoundRect(wui::Rect{box.x + 4.0f, yy - 0.8f, 5.0f, 1.6f}, 0.8f, secondary);
                ctx.FillRoundRect(wui::Rect{box.x + 11.0f, yy - 0.8f, 5.0f, 1.6f}, 0.8f, secondary);
                ctx.FillRoundRect(wui::Rect{box.x + 18.0f, yy - 0.8f, 2.0f, 1.6f}, 0.8f, secondary);
            }
            break;
        case SlashKind::Link: {
            // Two interlocking rounded-rect rings rotated -35 degrees.
            wui::PaintTransform tr;
            tr.pivot = {cx, cy};
            tr.rotation = -35.0f;
            ctx.PushTransform(tr);
            ctx.StrokeRect(wui::Rect{cx - 11.0f, cy - 5.0f, 11.0f, 10.0f}, accent, 1.6f, 4.0f);
            ctx.StrokeRect(wui::Rect{cx, cy - 5.0f, 11.0f, 10.0f}, accent, 1.6f, 4.0f);
            ctx.PopTransform();
            break;
        }
        case SlashKind::Task:
            ctx.StrokeRect(wui::Rect{cx - 8.0f, cy - 8.0f, 16.0f, 16.0f}, accent, 1.5f, 3.5f);
            ctx.DrawLine({cx - 4.0f, cy + 0.5f}, {cx - 1.0f, cy + 3.5f}, accent, 1.8f);
            ctx.DrawLine({cx - 1.0f, cy + 3.5f}, {cx + 4.5f, cy - 3.0f}, accent, 1.8f);
            break;
        case SlashKind::Table:
            ctx.StrokeRect(wui::Rect{box.x + 2.5f, box.y + 4.5f, 19.0f, 15.0f}, accent, 1.4f, 2.0f);
            ctx.DrawLine({box.x + 2.5f, box.y + 10.0f}, {box.x + 21.5f, box.y + 10.0f}, accent, 1.2f);
            ctx.DrawLine({cx, box.y + 10.0f}, {cx, box.y + 19.5f}, accent, 1.2f);
            break;
        case SlashKind::Image:
            ctx.StrokeRect(wui::Rect{box.x + 2.5f, box.y + 4.0f, 19.0f, 16.0f}, accent, 1.4f, 2.5f);
            ctx.FillEllipse(wui::Rect{box.x + 6.5f, box.y + 7.0f, 3.4f, 3.4f}, accent);
            ctx.DrawLine({box.x + 4.5f, box.y + 17.5f}, {box.x + 10.0f, box.y + 12.0f}, accent, 1.4f);
            ctx.DrawLine({box.x + 10.0f, box.y + 12.0f}, {box.x + 13.5f, box.y + 15.5f}, accent, 1.4f);
            ctx.DrawLine({box.x + 13.5f, box.y + 15.5f}, {box.x + 16.5f, box.y + 12.5f}, accent, 1.4f);
            ctx.DrawLine({box.x + 16.5f, box.y + 12.5f}, {box.x + 19.5f, box.y + 17.5f}, accent, 1.4f);
            break;
        case SlashKind::InlineCode:
            centerText(L"</>", 11.0f, wui::WeightSemiBold);
            break;
        case SlashKind::Bold:
            centerText(L"B", 15.0f, wui::WeightBold);
            break;
        case SlashKind::Italic:
            centerText(L"I", 15.0f, wui::WeightSemiBold, true);
            break;
        case SlashKind::MathBlock:
            centerText(L"∑", 17.0f, wui::WeightSemiBold, false, kIconFont);
            break;
        case SlashKind::Highlight:
            ctx.DrawText(L"A", wui::Rect{box.x, box.y + 1.0f, box.w, 17.0f}, accent,
                         13.5f, wui::WeightBold, wui::TextAlign::Center, kIconFont);
            ctx.FillRoundRect(wui::Rect{box.x + 4.0f, box.y + 18.0f, 16.0f, 3.0f}, 1.5f, accent);
            break;
        case SlashKind::Mermaid:
            ctx.StrokeRect(wui::Rect{cx - 7.0f, box.y + 2.5f, 14.0f, 6.0f}, accent, 1.4f, 2.0f);
            ctx.DrawLine({cx, box.y + 8.5f}, {cx, box.y + 14.5f}, accent, 1.4f);
            ctx.StrokeRect(wui::Rect{cx - 7.0f, box.y + 14.5f, 14.0f, 6.5f}, accent, 1.4f, 3.0f);
            break;
    }
}

} // namespace

const std::vector<SlashCommandDef>& SlashCommandCatalog() {
    static const std::vector<SlashCommandDef> kCatalog = {
        {SlashKind::Text, kBasic, L"文本", L"Text", "text plain wz wb wenben"},
        {SlashKind::Heading1, kBasic, L"一级标题", L"#", "h1 1 heading1 bt1 yiji bt"},
        {SlashKind::Heading2, kBasic, L"二级标题", L"##", "h2 2 heading2 bt2 erji bt"},
        {SlashKind::Heading3, kBasic, L"三级标题", L"###", "h3 3 heading3 bt3 sanji bt"},
        {SlashKind::OrderedList, kBasic, L"有序列表", L"1.", "ol 1. numberlist yxlb ordered"},
        {SlashKind::BulletList, kBasic, L"无序列表", L"-", "ul - bullet wxlb unordered"},
        {SlashKind::CodeBlock, kBasic, L"代码块", L"```", "code kdm dm cpp python js codeblock"},
        {SlashKind::Quote, kBasic, L"引用", L">", "quote yy yinyong ziyin blockquote"},
        {SlashKind::Divider, kBasic, L"分隔线", L"---", "hr divider fgx line separator"},
        {SlashKind::Link, kBasic, L"链接", L"[]()", "link url lj"},
        {SlashKind::Task, kCommon, L"任务", L"- [ ]", "task todo checklist rw"},
        {SlashKind::Table, kCommon, L"表格", L"| |", "table bg biaoge grid"},
        {SlashKind::Image, kCommon, L"图片", L"![]()", "image img pic tp tupian"},
        {SlashKind::InlineCode, kCommon, L"行内代码", L"`", "inlinecode hwdm code inline"},
        {SlashKind::Bold, kCommon, L"粗体", L"**", "bold cu ct b"},
        {SlashKind::Italic, kCommon, L"斜体", L"*", "italic xt xieti i"},
        {SlashKind::MathBlock, kCommon, L"数学公式", L"$$", "math gs formula latex"},
        {SlashKind::Highlight, kCommon, L"高亮", L"==", "highlight mark gl gaoliang"},
        {SlashKind::Mermaid, kCommon, L"流程图", L"mermaid", "mermaid flow lct flowchart graph"},
    };
    return kCatalog;
}

std::vector<const SlashCommandDef*> FilterSlashCommands(const std::wstring& query) {
    std::wstring wq = query;
    size_t begin = 0, end = wq.size();
    while (begin < end && (wq[begin] == L' ' || wq[begin] == L'\t')) ++begin;
    while (end > begin && (wq[end - 1] == L' ' || wq[end - 1] == L'\t')) --end;
    wq = wq.substr(begin, end - begin);
    const std::wstring wl = LowerWide(wq);

    std::vector<const SlashCommandDef*> out;
    for (const auto& def : SlashCommandCatalog()) {
        if (wq.empty()) {
            out.push_back(&def);
            continue;
        }
        const std::wstring labelLower = LowerWide(def.label);
        const std::string kwLower = LowerAscii(def.keywords);
        // ASCII queries can also be matched against UTF-8 keywords (all keywords
        // for slash aliases are ASCII tokens we check in lowercase ASCII below).
        std::string asciiQ;
        bool asciiOnly = true;
        for (wchar_t c : wl) {
            if (c < 0x80) asciiQ.push_back(static_cast<char>(c));
            else { asciiOnly = false; break; }
        }
        bool match = labelLower.find(wl) != std::wstring::npos;
        if (!match && asciiOnly) match = kwLower.find(asciiQ) != std::string::npos;
        if (match) out.push_back(&def);
    }
    return out;
}

SlashTrigger DetectSlashTrigger(const std::string& lineText, size_t caretRel,
                                bool inCodeOrMathBlock) {
    SlashTrigger out;
    if (inCodeOrMathBlock || caretRel == 0 || caretRel > lineText.size()) return out;
    const size_t slash = lineText.rfind('/', caretRel - 1);
    if (slash == std::string::npos || slash >= caretRel) return out;
    if (slash > 0 && lineText[slash - 1] != ' ' && lineText[slash - 1] != '\t') {
        // Only line start or whitespace before `/` triggers block commands, so
        // URLs (`https://`) and paths (`a/b`) never open the menu.
        return out;
    }
    const size_t queryLen = caretRel - (slash + 1);
    if (queryLen > 80) return out;
    for (size_t i = slash + 1; i < caretRel; ++i) {
        const unsigned char c = static_cast<unsigned char>(lineText[i]);
        if (c <= 0x20) return out; // whitespace ends the slash token
    }
    out.active = true;
    out.slashRel = slash;
    out.query = wui::Utf8ToWide(lineText.substr(slash + 1, queryLen));
    return out;
}

SlashInsertion BuildSlashInsertion(SlashKind kind, bool afterText) {
    SlashInsertion r;
    switch (kind) {
        case SlashKind::Text:
            r.text = "";
            r.caret = 0;
            break;
        case SlashKind::Heading1:
            r.text = "# ";
            r.caret = 2;
            break;
        case SlashKind::Heading2:
            r.text = "## ";
            r.caret = 3;
            break;
        case SlashKind::Heading3:
            r.text = "### ";
            r.caret = 4;
            break;
        case SlashKind::OrderedList:
            r.text = "1. ";
            r.caret = 3;
            break;
        case SlashKind::BulletList:
            r.text = "- ";
            r.caret = 2;
            break;
        case SlashKind::CodeBlock:
            r.text = "```\n\n```\n";
            r.caret = 4;
            break;
        case SlashKind::Quote:
            r.text = "> ";
            r.caret = 2;
            break;
        case SlashKind::Divider:
            r.text = "---\n";
            r.caret = 4;
            break;
        case SlashKind::Link: {
            r.text = "[文字](url)";
            r.caret = 1 + 6 + 2; // start of "url" after "[" + "文字"(6B) + "]("
            r.selAnchor = r.caret + 3;
            break;
        }
        case SlashKind::Task:
            r.text = "- [ ] ";
            r.caret = 6;
            break;
        case SlashKind::Table:
            r.text = "| 列 1 | 列 2 |\n| --- | --- |\n|  |  |\n";
            r.caret = 2;
            break;
        case SlashKind::Image: {
            const size_t bangOpen = 2; // "!["
            r.text = "![图片](url)";
            r.caret = bangOpen + 6 + 2; // after "![图片]("
            r.selAnchor = r.caret + 3;
            break;
        }
        case SlashKind::InlineCode:
            r.text = "``";
            r.caret = 1;
            break;
        case SlashKind::Bold: {
            r.text = "**粗体**";
            r.caret = 2 + 6; // end of "粗体" (2 asterisks + 6 UTF-8 bytes)
            r.selAnchor = 2;
            break;
        }
        case SlashKind::Italic: {
            r.text = "*斜体*";
            r.caret = 1 + 6;
            r.selAnchor = 1;
            break;
        }
        case SlashKind::MathBlock:
            r.text = "$$\n\n$$\n";
            r.caret = 4;
            break;
        case SlashKind::Highlight: {
            r.text = "==高亮==";
            r.caret = 2 + 6;
            r.selAnchor = 2;
            break;
        }
        case SlashKind::Mermaid:
            r.text = "```mermaid\ngraph TD\n  A[开始] --> B[结束]\n```\n";
            r.caret = std::string("```mermaid\ngraph TD\n").size();
            break;
    }

    const bool inlineKind = (kind == SlashKind::Link || kind == SlashKind::Image ||
                             kind == SlashKind::InlineCode || kind == SlashKind::Bold ||
                             kind == SlashKind::Italic || kind == SlashKind::Highlight);
    if (afterText && !inlineKind) {
        r.text = "\n" + r.text;
        ++r.caret;
        if (r.selAnchor != static_cast<size_t>(-1)) ++r.selAnchor;
    }
    return r;
}

SlashMenuLayer::SlashMenuLayer() {
    filtered_ = FilterSlashCommands(L"");
    selected_ = filtered_.empty() ? -1 : 0;
    RebuildRows();
}

void SlashMenuLayer::RebuildRows() {
    rows_.clear();
    const wchar_t* lastGroup = nullptr;
    float y = 0.0f;
    for (size_t i = 0; i < filtered_.size(); ++i) {
        const SlashCommandDef* def = filtered_[i];
        if (def->group != lastGroup) {
            rows_.push_back({true, def->group, 0, y, kGroupH});
            y += kGroupH;
            lastGroup = def->group;
        }
        rows_.push_back({false, nullptr, i, y, kItemH});
        y += kItemH;
    }
}

float SlashMenuLayer::ContentHeight() const {
    return rows_.empty() ? 0.0f : (rows_.back().y + rows_.back().h);
}

float SlashMenuLayer::ListHeight() const {
    // Keep the whole card inside small or high-DPI windows: shrink the list
    // viewport (scrolling still reaches every item) instead of overflowing.
    const float availListH = std::max(64.0f, bounds_.h - 24.0f - kHeaderH - kFooterH);
    const float cap = std::min(kMaxListH, availListH);
    if (filtered_.empty()) return std::min(48.0f, cap);
    const float h = ContentHeight();
    return h < cap ? h : cap;
}

void SlashMenuLayer::SetQuery(const std::wstring& query) {
    if (query_ == query) return;
    query_ = query;
    filtered_ = FilterSlashCommands(query_);
    selected_ = filtered_.empty() ? -1 : 0;
    scrollOffset_ = 0.0f;
    RebuildRows();
}

SlashKind SlashMenuLayer::SelectedKind() const {
    if (selected_ >= 0 && selected_ < static_cast<int>(filtered_.size())) {
        return filtered_[static_cast<size_t>(selected_)]->kind;
    }
    return SlashKind::Text;
}

void SlashMenuLayer::ClampScroll() {
    const float maxScroll = MaxScroll();
    if (scrollOffset_ < 0.0f) scrollOffset_ = 0.0f;
    if (scrollOffset_ > maxScroll) scrollOffset_ = maxScroll;
}

void SlashMenuLayer::EnsureSelectedVisible() {
    if (selected_ < 0) { ClampScroll(); return; }
    // Find the item row for selected_.
    float top = 0.0f, bottom = 0.0f;
    bool found = false;
    for (const auto& r : rows_) {
        if (!r.group && static_cast<int>(r.item) == selected_) {
            top = r.y;
            bottom = r.y + r.h;
            found = true;
            break;
        }
    }
    if (found) {
        const float viewH = ListHeight();
        float wantedTop = top;
        // Include an immediately preceding group header when scrolling up.
        for (size_t i = 0; i < rows_.size(); ++i) {
            if (!rows_[i].group && static_cast<int>(rows_[i].item) == selected_) {
                if (i > 0 && rows_[i - 1].group) wantedTop = rows_[i - 1].y;
                break;
            }
        }
        if (wantedTop < scrollOffset_) scrollOffset_ = wantedTop;
        if (bottom > scrollOffset_ + viewH) scrollOffset_ = bottom - viewH;
    }
    ClampScroll();
}

void SlashMenuLayer::MoveSelection(int delta) {
    const int n = static_cast<int>(filtered_.size());
    if (n == 0 || delta == 0) return;
    int next = selected_;
    if (next < 0) next = 0;
    else next = ((next + delta) % n + n) % n;
    selected_ = next;
    EnsureSelectedVisible();
}

bool SlashMenuLayer::ExecuteIndex(size_t index) {
    if (index >= filtered_.size()) return false;
    const SlashKind kind = filtered_[index]->kind;
    selected_ = static_cast<int>(index);
    active_ = false;
    if (OnSelect) OnSelect(kind);
    return true;
}

bool SlashMenuLayer::ExecuteSelected() {
    if (!active_ || !HasSelection()) return false;
    return ExecuteIndex(static_cast<size_t>(selected_));
}

wui::Rect SlashMenuLayer::CardRect() const {
    const float totalH = kHeaderH + ListHeight() + kFooterH;
    float x = anchor_.x - 4.0f;
    const float yBelow = anchor_.y + anchor_.lineHeight + 6.0f;
    const float yAbove = anchor_.y - totalH - 6.0f;
    float y = yBelow;
    const float maxW = std::max(200.0f, bounds_.w - 16.0f);
    const float w = std::min(kCardWidth, maxW);
    // Prefer below the caret, flip above when only above fits, and always clamp
    // the final card inside the window bounds (an anchor can briefly sit outside
    // the viewport while the editor scrolls).
    if (yBelow + totalH > bounds_.h - 8.0f && yAbove >= 8.0f) {
        y = yAbove;
    }
    if (x + w > bounds_.w - 8.0f) x = bounds_.w - w - 8.0f;
    if (x < 8.0f) x = 8.0f;
    const float maxY = std::max(4.0f, bounds_.h - totalH - 4.0f);
    y = std::clamp(y, 4.0f, maxY);
    return {x, y, w, totalH};
}

int SlashMenuLayer::ItemAt(const wui::Point& p) const {
    const wui::Rect card = CardRect();
    const float listTop = card.y + kHeaderH;
    const float listBottom = listTop + ListHeight();
    if (p.y < listTop || p.y >= listBottom || p.x < card.x || p.x >= card.Right()) return -1;
    const float relY = (p.y - listTop) + scrollOffset_;
    for (const auto& r : rows_) {
        if (r.group) continue;
        if (relY >= r.y && relY < r.y + r.h) return static_cast<int>(r.item);
    }
    return -1;
}

bool SlashMenuLayer::OnKeyDown(int vk, int modifiers) {
    if (!active_) return false;
    // Ctrl/Alt chords (Ctrl+S, Ctrl+F, Ctrl+B, ...) belong to the editor/host.
    if (modifiers & (wui::ModCtrl | wui::ModAlt)) return false;
    switch (vk) {
        case wui::KeyUp:
            MoveSelection(-1);
            return true;
        case wui::KeyDown:
            MoveSelection(1);
            return true;
        case wui::KeyPageUp:
            MoveSelection(-7);
            return true;
        case wui::KeyPageDown:
            MoveSelection(7);
            return true;
        case wui::KeyReturn:
        case wui::KeyTab:
            return ExecuteSelected();
        case wui::KeyEscape:
            active_ = false;
            return true;
        default:
            return false;
    }
}

bool SlashMenuLayer::OnPointerDown(const wui::Point& p) {
    if (!active_) return false;
    const wui::Rect card = CardRect();
    if (!card.Contains(p)) {
        // Light dismiss: close without swallowing the click so the user can
        // place the caret elsewhere immediately (same as native menus).
        active_ = false;
        return false;
    }
    const int idx = ItemAt(p);
    if (idx >= 0) ExecuteIndex(static_cast<size_t>(idx));
    // Inside card (header, group label, footer, padding): keep menu open.
    return true;
}

void SlashMenuLayer::OnPointerMove(const wui::Point& p) {
    if (!active_) return;
    const int idx = ItemAt(p);
    if (idx >= 0 && idx != selected_) {
        selected_ = idx;
        EnsureSelectedVisible();
    }
}

bool SlashMenuLayer::OnWheel(float deltaLines) {
    if (!active_) return false;
    scrollOffset_ -= deltaLines * 16.0f;
    ClampScroll();
    return true;
}

void SlashMenuLayer::Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    if (!active_) return;
    const wui::Color cardBg = TokenColor(palette, wui::Token::CardBackground);
    const wui::Color border = TokenColor(palette, wui::Token::CardBorder);
    const wui::Color primary = TokenColor(palette, wui::Token::TextPrimary);
    const wui::Color secondary = TokenColor(palette, wui::Token::TextSecondary);
    const wui::Color disabled = TokenColor(palette, wui::Token::TextDisabled);
    const wui::Color accent = TokenColor(palette, wui::Token::Accent);
    const wui::Color hoverFill = TokenColor(palette, wui::Token::ControlFillHover);

    const wui::Rect card = CardRect();
    // Layered soft shadow (matches Jmark's card/dialog shadow language, no scrim:
    // the document behind stays bright and editable).
    const float shadowAlpha = (palette.colors[static_cast<int>(wui::Token::AppBackground)].r < 0.5f)
                                  ? 0.26f : 0.10f;
    ctx.FillRoundRect(wui::Rect{card.x - 3.0f, card.y - 2.0f, card.w + 6.0f, card.h + 8.0f},
                      11.0f, wui::Color{0.0f, 0.0f, 0.0f, shadowAlpha * 0.45f});
    ctx.FillRoundRect(wui::Rect{card.x - 1.0f, card.y - 1.0f, card.w + 2.0f, card.h + 5.0f},
                      9.0f, wui::Color{0.0f, 0.0f, 0.0f, shadowAlpha * 0.6f});
    ctx.FillRoundRect(card, 8.0f, cardBg);
    ctx.StrokeRect(card, border, 1.0f, 8.0f);

    // Top query bar: accent `/` + live query, or grey placeholder "输入关键词".
    const float left = card.x + 14.0f;
    ctx.DrawText(L"/", wui::Rect{left, card.y + 4.0f, 16.0f, kHeaderH - 8.0f},
                 accent, 17.0f, wui::WeightSemiBold, wui::TextAlign::Left, kIconFont);
    const std::wstring shownQuery = query_.empty() ? L"输入关键词" : query_;
    ctx.DrawText(shownQuery,
                 wui::Rect{left + 18.0f, card.y + 4.0f, card.w - 104.0f, kHeaderH - 8.0f},
                 query_.empty() ? disabled : primary, 14.0f,
                 query_.empty() ? wui::WeightNormal : wui::WeightSemiBold,
                 wui::TextAlign::Left, kUiFont);

    const std::wstring countText = std::to_wstring(filtered_.size()) + L" 项";
    ctx.DrawText(countText, wui::Rect{card.Right() - 64.0f, card.y + 4.0f, 52.0f, kHeaderH - 8.0f},
                 secondary, 11.0f, wui::WeightNormal, wui::TextAlign::Right, kUiFont);
    ctx.FillRect(wui::Rect{card.x + 1.0f, card.y + kHeaderH - 0.5f, card.w - 2.0f, 1.0f}, border);

    // List viewport (clipped so rows never spill into header/footer or off-card).
    const float listTop = card.y + kHeaderH;
    const float listH = ListHeight();
    ctx.PushClip(wui::Rect{card.x + 1.0f, listTop, card.w - 2.0f, listH});
    if (filtered_.empty()) {
        ctx.DrawText(L"无匹配命令", wui::Rect{card.x, listTop, card.w, listH},
                     secondary, 13.0f, wui::WeightNormal, wui::TextAlign::Center, kUiFont);
    } else {
        const float pad = 6.0f;
        for (const auto& r : rows_) {
            const float ry = listTop + r.y - scrollOffset_;
            if (ry + r.h < listTop || ry > listTop + listH) continue;
            if (r.group) {
                ctx.DrawText(r.label, wui::Rect{left + 4.0f, ry + 2.0f, card.w - 32.0f, r.h - 2.0f},
                             secondary, 11.0f, wui::WeightSemiBold, wui::TextAlign::Left, kUiFont);
                continue;
            }
            const SlashCommandDef& def = *filtered_[r.item];
            const bool selected = static_cast<int>(r.item) == selected_;
            if (selected) {
                wui::Rect rowRect{card.x + pad, ry + 1.0f, card.w - pad * 2.0f, r.h - 2.0f};
                ctx.FillRoundRect(rowRect, 6.0f, hoverFill);
                // Accent selection indicator on the leading edge.
                ctx.FillRoundRect(wui::Rect{rowRect.x + 2.0f, rowRect.y + 6.0f, 3.0f, rowRect.h - 12.0f},
                                  1.5f, accent);
            }

            const wui::Rect iconBox{card.x + 14.0f, ry + 4.0f, 24.0f, 24.0f};
            DrawSlashIcon(ctx, def.kind, iconBox, accent, secondary);
            const float labelX = iconBox.Right() + 12.0f;
            ctx.DrawText(def.label, wui::Rect{labelX, ry, card.w - (labelX - card.x) - 54.0f, r.h},
                         primary, 13.5f, wui::WeightNormal, wui::TextAlign::Left, kUiFont);
            ctx.DrawText(def.hint, wui::Rect{card.Right() - 62.0f, ry, 46.0f, r.h},
                         disabled, 10.5f, wui::WeightNormal, wui::TextAlign::Right, kIconFont);
        }

        // Slim scrollbar when content overflows the viewport.
        if (ContentHeight() > listH && MaxScroll() > 0.0f) {
            const float trackH = listH - 8.0f;
            const float thumbH = std::max(24.0f, trackH * (listH / ContentHeight()));
            const float thumbY = listTop + 4.0f +
                (trackH - thumbH) * (scrollOffset_ / MaxScroll());
            wui::Color thumb = accent;
            thumb.a = 0.35f;
            ctx.FillRoundRect(wui::Rect{card.Right() - 5.0f, thumbY, 2.5f, thumbH}, 1.2f, thumb);
        }
    }
    ctx.PopClip();

    // Footer key-hint strip with hairline divider.
    const float footerY = card.y + kHeaderH + listH;
    ctx.FillRect(wui::Rect{card.x + 1.0f, footerY - 0.5f, card.w - 2.0f, 1.0f}, border);
    ctx.DrawText(L"↑↓ 选择   Enter 插入   Esc 关闭",
                 wui::Rect{card.x + 14.0f, footerY, card.w - 28.0f, kFooterH},
                 secondary, 10.5f, wui::WeightNormal, wui::TextAlign::Left, kUiFont);
}

} // namespace jrim
