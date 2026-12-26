// SPDX-License-Identifier: MIT
// Typora/Obsidian-style slash command menu (`/`), rendered as a non-modal
// Jmark-themed overlay. Typing continues into the document right after `/`;
// the menu reads the live `/query` token to filter and replaces that token
// when a command is chosen (Enter, Tab, or click).
#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "Core.h"
#include "Overlay.h"
#include "TextInput.h"

namespace jrim {

enum class SlashKind : unsigned char {
    Text, Heading1, Heading2, Heading3,
    OrderedList, BulletList, CodeBlock, Quote, Divider, Link,
    Task, Table, Image, InlineCode, Bold, Italic, MathBlock, Highlight, Mermaid,
};

struct SlashCommandDef {
    SlashKind kind;
    const wchar_t* group;      // Group header, e.g. L"基础" / L"常用"
    const wchar_t* label;      // Primary display label
    const wchar_t* hint;       // Right-aligned subtle hint (Markdown syntax or alias)
    const char* keywords;      // Space-separated lowercase aliases (English, pinyin, initials)
};

const std::vector<SlashCommandDef>& SlashCommandCatalog();

// Filters the catalog by Chinese label or ASCII keyword alias (case-insensitive
// substring match). An empty/whitespace-only query returns the full catalog in
// catalog order so group headers stay stable.
std::vector<const SlashCommandDef*> FilterSlashCommands(const std::wstring& query);

// Pure trigger detector for one source line. `caretRel` is the caret byte offset
// relative to the start of `lineText` (which excludes line breaks). A `/` starts
// a session only at line start or right after a space/tab, outside code/math
// blocks, with no whitespace between it and the caret. `slashRel` is relative to
// the start of `lineText`.
struct SlashTrigger {
    bool active = false;
    size_t slashRel = 0;
    std::wstring query;
};
SlashTrigger DetectSlashTrigger(const std::string& lineText, size_t caretRel,
                                bool inCodeOrMathBlock);

// Markdown replacement for the `/query` range. When `afterText` is true (text
// precedes `/` on the line), block-level snippets start with a newline so they
// still form a real Markdown block. `caret` and `selAnchor` are byte offsets
// relative to the start of `text` (`selAnchor == npos` means no selection).
struct SlashInsertion {
    std::string text;
    size_t caret = 0;
    size_t selAnchor = static_cast<size_t>(-1);
};
SlashInsertion BuildSlashInsertion(SlashKind kind, bool afterText);

class SlashMenuLayer final : public wui::OverlayLayer {
public:
    SlashMenuLayer();

    // Window bounds (DIPs) and caret anchor (window space, DIPs).
    void SetBounds(const wui::Rect& bounds) { bounds_ = bounds; }
    void SetAnchor(const wui::CompositionCaret& caret) {
        anchor_ = caret;
        ClampScroll();
    }

    void SetQuery(const std::wstring& query);
    const std::wstring& Query() const { return query_; }

    size_t ItemCount() const { return filtered_.size(); }
    int SelectedIndex() const { return selected_; }
    bool HasSelection() const { return selected_ >= 0 && !filtered_.empty(); }
    SlashKind SelectedKind() const;
    float ScrollOffset() const { return scrollOffset_; }

    void MoveSelection(int delta);
    bool ExecuteSelected();
    bool ExecuteIndex(size_t index);

    // Card rectangle in window space (flips above the caret near the bottom).
    wui::Rect CardRect() const;
    bool ContainsPoint(const wui::Point& p) const { return CardRect().Contains(p); }

    wui::Rect Bounds() const override { return CardRect(); }
    void Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    bool OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point&) override {}
    void OnPointerMove(const wui::Point& p) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool Active() const override { return active_; }
    bool LightDismiss() const override { return true; }
    bool IsModal() const override { return false; }
    std::wstring AutomationName() const override { return L"斜杠命令菜单"; }

    // `deltaLines` follows the widget wheel convention: positive = wheel up.
    bool OnWheel(float deltaLines);

    // Invoked after ExecuteSelected/ExecuteIndex marks the layer inactive. The
    // host detaches/cleans the layer later (never destroys it from inside here).
    std::function<void(SlashKind)> OnSelect;

    static constexpr float kCardWidth = 280.0f;
    static constexpr float kHeaderH = 42.0f;
    static constexpr float kMaxListH = 304.0f;
    static constexpr float kFooterH = 28.0f;
    static constexpr float kItemH = 32.0f;
    static constexpr float kGroupH = 26.0f;

private:
    struct Row {
        bool group = false;
        const wchar_t* label = nullptr; // group header text
        size_t item = 0;                // index into filtered_ when !group
        float y = 0.0f;                 // relative to list content top
        float h = 0.0f;
    };

    void RebuildRows();
    float ContentHeight() const;
    float ListHeight() const;
    float MaxScroll() const { return std::max(0.0f, ContentHeight() - ListHeight()); }
    void ClampScroll();
    void EnsureSelectedVisible();
    // Index into filtered_ at window-space point p, or -1 (header/footer/group).
    int ItemAt(const wui::Point& p) const;

    wui::Rect bounds_{0.0f, 0.0f, 1000.0f, 700.0f};
    wui::CompositionCaret anchor_{120.0f, 120.0f, 24.0f};
    std::wstring query_;
    std::vector<const SlashCommandDef*> filtered_;
    std::vector<Row> rows_;
    int selected_ = 0;
    float scrollOffset_ = 0.0f;
    bool active_ = true;
};

} // namespace jrim
