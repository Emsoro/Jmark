// SPDX-License-Identifier: MIT
#pragma once

#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Core.h"
#include "Inline.h"
#include "Widget.h"

#include "AppState.h"

namespace jrim {

constexpr float kTitleHeight = 40.0f;

// ---------------------------------------------------------------------------
// Self-drawn title bar. The host keeps a native caption hit-test for the empty
// middle band (Aero Snap / double-click), and returns HTCLIENT for everything
// this widget reports interactive.
// ---------------------------------------------------------------------------
class TitleBarWidget final : public wui::Widget {
public:
    explicit TitleBarWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    void OnPointerLeave() override;

    bool IsInteractive(float x, float y) const;
    std::function<void(int, wui::Point)> OnMenu;   // menu id -> screen-space anchor
    std::function<void()> OnWindowButton;          // -1 min, 0 max, 1 close (via tag)

    void SetWindowButtonHandler(std::function<void(int)> h) { onWindowButton_ = std::move(h); }
    void SetModeButtonHandler(std::function<void()> h) { onModeButton_ = std::move(h); }

private:
    int Hit(float x, float y) const;
    std::shared_ptr<AppState> state_;
    int hover_ = 0;
    int pressed_ = 0;
    std::function<void(int)> onWindowButton_;
    std::function<void()> onModeButton_;
    std::shared_ptr<const wui::Bitmap> icon_;
    mutable bool iconTried_ = false;
};

// ---------------------------------------------------------------------------
// Command bar: file actions, view modes, table helpers, theme.
// ---------------------------------------------------------------------------
class ToolBarWidget final : public wui::Widget {
public:
    explicit ToolBarWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;

    std::function<void(int, wui::Point)> OnMenu;

private:
    struct Button { float x; float w; const wchar_t* label; Command command; };
    int Hit(float x, float y) const;
    std::vector<Button> Buttons() const;

    std::shared_ptr<AppState> state_;
    int hover_ = -1;
    int pressed_ = -1;
};

// ---------------------------------------------------------------------------
// Source editor: virtualised lines, per-token colouring, caret/selection,
// clipboard, inverse-op undo. The TextBuffer is the single source of truth.
// ---------------------------------------------------------------------------
class SourceEditorWidget final : public wui::Widget {
public:
    explicit SourceEditorWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    bool OnPointerWheel(float deltaLines) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool OnChar(wchar_t ch) override;
    bool Focusable() const override { return true; }
    void RevealCaret();
    wui::CompositionCaret ImeCaret() const override;
    void SetComposition(const std::wstring& text) override;
    void CommitComposition(const std::wstring& text) override;
    void CancelComposition() override;
    bool Composing() const override { return !composition_.empty(); }
    void OnContextMenu(const wui::Point& p);

    // Right-click insert menu (headings, tables, links, images) anchored in window space.
    std::function<void(wui::Point)> OnContextMenuRequest;

    // Paste is delegated to the host so a clipboard image can be saved into the
    // document's assets folder instead of being ignored.
    std::function<void()> OnPaste;

private:
    struct WrapRow { size_t line = 0; size_t begin = 0; size_t end = 0; };

    void EnsureWrapLayout() const;
    float WrapWidth() const;
    size_t VisualRowCount() const;
    size_t RowAt(float y) const;
    float RowY(size_t row) const;
    size_t RowOfOffset(size_t offset) const;
    std::pair<size_t, float> CharAtRow(size_t row, float x,
                                       const wui::ThemePalette& palette) const;
    float SourceCharWidth(wchar_t ch) const;
    size_t CaretRow() const;
    float CaretX(size_t offset, const wui::ThemePalette& palette) const;
    float ContentHeight() const;
    void ApplyScroll(float value);
    void MoveCaretTo(size_t offset, bool extend,
                     size_t row = static_cast<size_t>(-1));
    void SelectAll();
    void InsertText(const std::string& utf8);

    float S(float base) const { return state_->Scale(base); }
    float LineH() const { return state_->LineHeight(); }
    float PreviewTopPad() const { return S(10.0f); }

    std::shared_ptr<AppState> state_;
    mutable std::vector<WrapRow> wrapRows_;
    // Advance widths are pure metrics; the map is dropped wholesale once it grows
    // past a bound instead of tracking recency.
    mutable std::unordered_map<wchar_t, float> glyphWidths_;
    static constexpr size_t kMaxGlyphWidths = 4096;
    mutable float wrapWidth_ = -1.0f;
    mutable float wrapFontScale_ = -1.0f;
    mutable unsigned long long wrapRevision_ = ~0ULL;
    mutable size_t wrapBufferSize_ = 0;
    mutable size_t wrapLineCount_ = 0;
    mutable size_t caretRow_ = 0;
    mutable unsigned long long caretRowRevision_ = ~0ULL;
    mutable size_t caretRowBufferSize_ = 0;
    bool selecting_ = false;
    bool scrolling_ = false;
    float dragStartY_ = 0.0f;
    float dragStartScroll_ = 0.0f;
    std::wstring composition_;
};

// ---------------------------------------------------------------------------
// Rendered preview. Virtualised by the Fenwick row index; only visible blocks
// are parsed into inline runs and laid out. Table helpers are hit-tested here.
// ---------------------------------------------------------------------------
class PreviewWidget final : public wui::Widget {
public:
    explicit PreviewWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    // PDF 导出/打印专用：按文档绝对坐标切分与绘制，复用 PaintBlock，但不画
    // 选区/光标/滚动条/语言标签/复制按钮，也不修改 editRows_ 等交互状态。
    // MeasurePrintSpans 的结果供外层分页器计算页区间，PaintPrintSlice 负责某一页的绘制。
    struct PrintSpan {
        float top = 0;
        float bottom = 0;
        bool keepWithNext = false;   // 标题等块：尽量不要与下一块拆在两页
        float lineOffset = 0.0f;     // 代码块首行文字相对块顶的偏移
        float linePitch = 0.0f;      // >0 表示可按行吸附硬切位置（避免切在半行字上）
    };
    std::vector<PrintSpan> MeasurePrintSpans(const wui::ThemePalette& palette);
    // 绘制落在 [sliceTop, sliceBottom) 文档区间内的部分；drawOffsetY 是文档 sliceTop
    // 在纸面上的起始 y（即页边距），故文档 y 绘制在 y - sliceTop + drawOffsetY。
    // 调用方需把 ctx 裁剪到本页内容区，跨页块即可在页边界自然截断。
    void PaintPrintSlice(wui::PaintCtx& ctx, const wui::ThemePalette& palette,
                         float sliceTop, float sliceBottom, float drawOffsetY);
    // 最后一页右下角的出版级署名（colophon）：暗金墨圆角底章 + 骏马标 +
    // 「Jmark / markdown editor print」双行字；rightEdge 为正文右边界，centerY 为页脚行中心。
    void PaintPrintColophon(wui::PaintCtx& ctx, float rightEdge, float centerY);
    void SetPrintBounds(const wui::Rect& r) { bounds_ = r; }
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    bool OnPointerWheel(float deltaLines) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool OnChar(wchar_t ch) override;
    bool Focusable() const override { return true; }
    wui::CompositionCaret ImeCaret() const override;
    void SetComposition(const std::wstring& text) override;
    void CommitComposition(const std::wstring& text) override;
    void CancelComposition() override;
    bool Composing() const override { return !composition_.empty(); }
    void OnContextMenu(const wui::Point& p);

    // Outline clicks jump the page to the block that starts on `line`.
    void RevealLine(size_t line);

    // Right-click insert menu (headings, tables, links, images) anchored in window space.
    std::function<void(wui::Point)> OnContextMenuRequest;
    // Right-click on a table cell opens the table menu instead of the insert menu.
    std::function<void(wui::Point)> OnTableContextMenuRequest;
    // Clicking the language tag on a code block (Mermaid included) asks the
    // host to pick a new fence language; the anchor is the click point.
    std::function<void(size_t, wui::Point)> OnCodeLanguageRequest;
    // Ctrl+click on a rendered link asks the host to open the URL in the
    // system browser. Plain clicks stay on the caret / edit path.
    std::function<void(const std::string&)> OnOpenLink;

    // A painted link run: the rectangle its text occupies on one visual row and
    // the destination it resolves to. Rebuilt on every paint, like tables_ and
    // taskBoxes_.
    struct LinkHit {
        wui::Rect rect{};
        std::string url;
        std::wstring label;
    };
    // Returns true when `p` hit a link and `ctrlDown` opened it instead of
    // moving the caret. Plain clicks return false so the normal caret path runs.
    bool HandleLinkClick(const wui::Point& p, bool ctrlDown);

private:
    struct LayoutCache {
        uint64_t key = 0;
        float height = 0.0f;
    };
    struct Hot {
        size_t block = static_cast<size_t>(-1);
        size_t row = 0;   // visual row: 0 = header, 1..N = body rows
        size_t col = 0;
    };
    // Painted clickable language pill on a code block (top-right corner).
    struct LangTag {
        size_t block = static_cast<size_t>(-1);
        wui::Rect rect{};
    };
    // Painted clickable "复制" button next to the language pill.
    struct CopyButton {
        size_t block = static_cast<size_t>(-1);
        wui::Rect rect{};
    };
    // Painted clickable task checkbox; stores the source line so the current
    // block can be resolved at click time (a paint may predate a re-parse).
    struct TaskBox {
        size_t line = 0;
        wui::Rect rect{};
    };
    // Painted <details> summary header; stores the group's opening line so the
    // click can resolve the group even after a re-parse.
    struct DetailsHeader {
        size_t groupLine = 0;
        wui::Rect rect{};
    };
    struct EditRow {
        size_t line = 0;
        size_t contentStart = 0; // absolute offset after block marker
        size_t contentEnd = 0;   // absolute offset one past the selectable text
        BlockKind kind = BlockKind::Paragraph;
        float top = 0.0f;
        float height = 0.0f;
        float fontSize = 0.0f;
        int weight = 0;
        float textLeft = 0.0f;
        // Where the renderer actually put each painted word: its source byte range,
        // its column and which visual row it landed on. A wrapped paragraph packs
        // several visual rows into one EditRow, so hit-testing and the highlight read
        // this instead of guessing the wrap a second time (which drifted whenever the
        // guess used a different column width than the painter).
        struct Word {
            size_t begin = 0;
            size_t end = 0;
            float x0 = 0.0f; // column offsets, relative to textLeft
            float x1 = 0.0f;
            int visual = 0;  // 0-based visual row inside the block
            unsigned flags = 0;  // inline style bits (bold, code, link, revealed...)
            std::string dest;    // link destination for kLink words
        };
        std::vector<Word> words;
        float pitch = 22.0f; // painted distance between two visual rows
        bool mono = false;  // monospace code rows measure with kMono, not kUi
    };

    // Cached inline layout of one table cell, built from EditRow::Word so the
    // same glyph geometry drives painting, caret, hit-testing and selection.
    struct CellWords {
        std::vector<EditRow::Word> words;
        float rowTop = 0.0f;     // y of the cell's row
        float cellLeft = 0.0f;   // absolute x of the cell content left edge
        float cellPadY = 0.0f;
        float lineH = 0.0f;
        int weight = 0;
    };
    struct TableGeom {
        size_t block = static_cast<size_t>(-1);
        wui::Rect rect{};
        std::vector<float> colX;
        std::vector<float> rowY;
        std::vector<float> rowH;   // per-row height after wrapping cell text
        std::vector<int> align;    // painted column alignment, for the cell caret
        size_t cols = 0;
        size_t rows = 0;
        // Cached per-cell inline layout from the last paint: the single source
        // of truth for painting, caret placement, hit-testing and selection so
        // revealed raw markup never drifts from the glyphs on screen.
        std::vector<std::vector<CellWords>> cells; // [visualRow][col]
    };

    // Replays the inline layout (same markup scan, fonts and break rule as the
    // painter) and returns one Word per painted word. `base` is the buffer offset
    // the source slice starts at, so every Word carries an absolute buffer range.
    static std::vector<EditRow::Word> LayoutWords(
        const std::string& source, size_t base, float width, float fontSize, int weight,
        const InlineRefs* refs = nullptr, Theme theme = kDefaultTheme,
        size_t revealAt = static_cast<size_t>(-1));

    // Inline layout for one table cell: LayoutWords plus per-visual-row alignment
    // (left / centre / right) folded into each Word's x0/x1. Used by cell paint,
    // caret hit-testing, selection bands and caret placement so all four agree
    // even when raw markup is revealed by the caret.
    std::vector<EditRow::Word> LayoutCellWords(
        const std::string& cellText, size_t base, float maxW, float fontSize, int weight,
        int align, float cellW, const InlineRefs* refs, Theme theme,
        size_t revealAt) const;
    float CellWordColumn(const EditRow::Word& word, size_t offset, float fontSize,
                         int weight) const;
    size_t CellCaretInWord(const EditRow::Word& word, float x, float fontSize,
                           int weight) const;

    // Glyph boundaries of a painted word, as (byte offset relative to the word,
    // absolute column). Both hit-testing and the selection bands read this, so the
    // caret and the highlight edge always land on the same pixel: measuring text
    // shorter than the whole word can pick a different font fallback and advance.
    std::vector<std::pair<size_t, float>> WordBoundaries(const EditRow& row,
                                                         const EditRow::Word& word) const;
    // Column of an arbitrary byte offset inside a painted word.
    float WordColumn(const EditRow& row, const EditRow::Word& word, size_t offset) const;

    // Cached visual-line map of one code block so scrolling a huge code block
    // seeks straight to the visible source lines instead of re-wrapping every
    // line from the top on each WM_PAINT.
    struct CodeLayoutEntry {
        size_t block = static_cast<size_t>(-1);
        uint64_t revision = 0;
        float maxW = 0.0f;
        float firstMaxW = 0.0f;
        float codeLineH = 0.0f;
        size_t firstLine = 0;
        size_t lineCount = 0;
        size_t visualLines = 0;
        std::vector<size_t> visualBefore;  // lineCount + 1 cumulative visual rows
        std::vector<unsigned char> commentBefore; // block-comment state before each line
    };
    const CodeLayoutEntry& EnsureCodeLayout(const Block& block, float maxW,
                                            float firstMaxW, float codeLineH);

    // `viewportTop`/`viewportBottom` are in the same screen coordinates as `y`
    // and let large code blocks retain only the visible lines. Printing passes
    // an unbounded viewport; `measureOnly` skips constructing paint data while
    // still returning the exact block height.
    float PaintBlock(wui::PaintCtx& ctx, const wui::ThemePalette& palette,
                     const Block& block, float y, float width,
                     const InlineRefs* refs = nullptr,
                     float viewportTop = -1.0e30f, float viewportBottom = 1.0e30f,
                     bool measureOnly = false);
    Hot TableCellAt(float x, float y) const;
    // A document can paint several tables in one frame. Keep every geometry so
    // hit tests and carets work for all of them, not only the last one painted.
    const TableGeom* TableAt(float x, float y) const;
    const TableGeom* TableForBlock(size_t block) const;
    // Language pill and "复制" button: painted per code block, hit-tested for
    // click / right-click. `rightX` is the code box's right edge.
    void DrawLanguageTag(wui::PaintCtx& ctx, const Block& block, float rightX, float topY);
    size_t LangTagAt(float x, float y) const;
    size_t CopyButtonAt(float x, float y) const;
    size_t TaskBoxAt(float x, float y) const;
    size_t DetailsHeaderAt(float x, float y) const;
    float ContentHeight() const;
    void ApplyScroll(float value);
    // Footnotes are scanned incrementally as the parser appends blocks. A
    // 100 MB document has ~700k blocks; rescanning them on every scroll frame
    // cost ~100 ms per paint and made the scrollbar crawl.
    struct FootnoteDef {
        size_t block = 0;
        std::string label;
    };
    struct FootnoteEntry {
        size_t block = 0;
        size_t number = 0;
    };
    void EnsureFootnoteCache() const;
    mutable uint64_t footnoteRevision_ = ~0ull;
    mutable size_t footnoteScanned_ = 0;
    mutable bool footnoteDirty_ = false;
    mutable std::vector<FootnoteDef> footnoteDefs_;
    mutable std::vector<std::string> footnoteLabels_;
    mutable std::unordered_map<std::string, size_t> footnoteNumbers_;
    mutable std::vector<FootnoteEntry> footnoteEntries_;
    std::shared_ptr<const wui::Bitmap> LoadPreviewImage(const std::string& src);
    float PaintImage(wui::PaintCtx& ctx, const std::string& markup,
                     float y, float width);
    float TextLeft() const;
    float TextWidth() const;
    // Byte offset (relative to a source slice starting at `base`) at which the
    // caret sits, for revealing the raw markup of the inline construct under it.
    // npos in source mode or when the caret precedes the slice.
    size_t RevealAt(size_t base) const;
    size_t CaretFromPoint(const wui::Point& p) const;
    size_t TableSourceLine(const Hot& cell) const;
    // Byte range of a cell's visible text in the source line. A character drag
    // is clamped to it so it can never swallow a '|' or a neighbouring cell.
    std::pair<size_t, size_t> TableCellContentRange(const Hot& cell) const;
    size_t TableCellCaret(const Hot& cell, const wui::Point& p) const;
    void AddTableEditRows(const Block& block, float fallbackY, float fallbackHeight);
    // Fenced code (including Mermaid) and math blocks paint several source lines as
    // one visual block. Give each source line its own EditRow so clicking, arrow keys
    // and typing land on the line the user aimed at instead of the fence marker.
    // One visual line of an expanded verbatim source (formula / Mermaid) after
    // soft-wrapping, with its absolute byte range in the buffer.
    struct VerbatimVisualLine {
        size_t line = 0;
        size_t begin = 0;
        size_t end = 0;
        std::wstring text;
    };
    std::vector<VerbatimVisualLine> WrapVerbatimSource(const Block& block, float maxW) const;
    void AddVerbatimEditRows(const Block& block, float y, float height);
    // Editable byte ranges (one per source line, markers excluded) for fenced
    // code and math blocks.
    // `maxLines` > 0 bounds the span list for huge code blocks painted with a
    // visual-line cap; hit-testing/caret mapping passes 0 (all lines).
    std::vector<std::pair<size_t, size_t>> VerbatimSpans(const Block& block,
                                                         size_t maxLines = 0) const;
    // A clicked math / Mermaid block shows its source above its rendering until
    // another block is clicked.
    bool IsVerbatimEditing(const Block& block) const;
    void SyncCaretView();
    // Typography the inline IME composition is drawn with: matches the heading
    // style when the caret sits in a heading, body text otherwise.
    void CompositionFont(float& size, int& weight) const;
    void DrawSelectionRows(wui::PaintCtx& ctx, const wui::ThemePalette& palette) const;
    void PaintFootnoteList(wui::PaintCtx& ctx, const wui::ThemePalette& palette,
                           float listTop, const InlineRefs* refs);
    float FootnoteListHeight() const {
        return 40.0f + 30.0f * static_cast<float>(footnoteEntries_.size());
    }

    float S(float base) const { return state_->Scale(base); }
    float LineH() const { return state_->LineHeight(); }
    float LinePitch() const { return state_->PreviewLinePitch(); }
    float RowGap() const { return state_->PreviewRowGap(); }
    float RowHeight() const { return state_->PreviewRowHeight(); }

    std::shared_ptr<AppState> state_;
    // Images are cached by path, but a document that scrolls through hundreds of
    // them would otherwise hold every decoded bitmap until the tab closes. The
    // deque keeps insertion order so the oldest entry can be dropped.
    std::unordered_map<std::string, std::shared_ptr<const wui::Bitmap>> imageCache_;
    std::deque<std::string> imageOrder_;
    static constexpr size_t kMaxCachedImages = 32;
    std::vector<LayoutCache> cache_;
    Hot hover_{};
    TableGeom table_{}; // geometry of the table currently being painted
    std::vector<TableGeom> tables_;
    std::vector<LangTag> langTags_;
    size_t hoverLang_ = static_cast<size_t>(-1);
    std::vector<CopyButton> copyButtons_;
    size_t hoverCopy_ = static_cast<size_t>(-1);
    size_t copiedBlock_ = static_cast<size_t>(-1); // "已复制" feedback, cleared on next pointer down
    std::vector<TaskBox> taskBoxes_;
    size_t hoverTask_ = static_cast<size_t>(-1);
    std::vector<LinkHit> links_;
    std::vector<DetailsHeader> detailsHeaders_;
    bool scrolling_ = false;
    bool selecting_ = false;
    // A drag that crossed a cell border is a cell-range drag from then on,
    // even if the pointer comes back to the cell where it started.
    bool crossedTableBorder_ = false;
    float dragStartY_ = 0.0f;
    float dragStartScroll_ = 0.0f;
    std::vector<EditRow> editRows_;
    std::list<CodeLayoutEntry> codeCache_;
    size_t revealLine_ = static_cast<size_t>(-1);
    int revealPasses_ = 0;
    int bottomPasses_ = 0;
    std::wstring composition_;
    float caretX_ = 0.0f;
    float caretY_ = 0.0f;
    float caretH_ = 20.0f;
    // PDF 导出打印模式：抑制交互性装饰与原地展开/选区绘制。
    bool printing_ = false;
    struct PrintUnit {
        size_t blockIndex = static_cast<size_t>(-1); // npos = 文末脚注列表
        float top = 0, bottom = 0;
    };
    std::vector<PrintUnit> printUnits_;
    struct PrintMeta {
        bool keepWithNext = false;
        float lineOffset = 0.0f;
        float linePitch = 0.0f;
    };
    std::vector<PrintMeta> printMeta_;
    std::shared_ptr<const wui::Bitmap> printIcon_; // 骏马标（资源 101 懒加载）
    bool printIconTried_ = false;
};

class SplitterWidget final : public wui::Widget {
public:
    explicit SplitterWidget(std::shared_ptr<AppState> state);
    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    bool Focusable() const override { return false; }
private:
    std::shared_ptr<AppState> state_;
    bool dragging_ = false;
};

class StatusBarWidget final : public wui::Widget {
public:
    explicit StatusBarWidget(std::shared_ptr<AppState> state);
    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    std::function<void(int, wui::Point)> OnMenu;
    std::function<void()> OnMenuToggle;
    std::function<void()> OnStatusToggle;

    // Window-space rect of the far bottom-right 源码/预览 chip. Clicking it
    // cycles the metrics through collapsed / full / chars-only.
    wui::Rect ModeChipRect() const;

    // Fold/unfold feedback: the chevron spins and the mark bounces. The host
    // pumps this once per 16 ms frame while it returns true.
    bool AdvanceAnimations(float dt);

private:
    int Hit(float x, float y) const;
    std::shared_ptr<AppState> state_;
    int hover_ = 0;
    int pressed_ = 0;
    std::shared_ptr<const wui::Bitmap> icon_;
    mutable bool iconTried_ = false;
    float toggleAnim_ = 1.0f; // 0 -> 1 progress; 1 means settled
    float logoAnim_ = 1.0f;
    float logoDir_ = 1.0f;    // +1 folds clockwise, -1 unfolds anticlockwise

    // The block counter changes every frame while a large file streams in.
    // Rebuilding and re-measuring the right-hand string that often is wasted
    // work; cache it for 100 ms but refresh at once on user-visible changes.
    mutable std::wstring statusText_;
    mutable float statusTextWidth_ = 0.0f;
    mutable float statusWidth_ = -1.0f;
    mutable size_t statusLine_ = 0;
    mutable size_t statusCol_ = 0;
    mutable size_t statusChars_ = 0;
    mutable Mode statusMode_ = Mode::Split;
    mutable bool statusMenu_ = false;
    mutable int statusLevel_ = -1;
    mutable std::chrono::steady_clock::time_point statusTextAt_{};
};

// Bottom floating search card, modelled on Obsidian's find bar but docked at the
// bottom of the editor area instead of covering its top-right corner. Find and
// mark share one row (the bookmark button toggles marking the current hit and a
// small counter badge shows the mark total); replace lives on a second row that
// unfolds from the leading chevron.
class FindBarWidget final : public wui::Widget {
public:
    explicit FindBarWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerLeave() override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool OnChar(wchar_t ch) override;
    bool Focusable() const override { return true; }
    wui::CompositionCaret ImeCaret() const override;
    void SetComposition(const std::wstring& text) override;
    void CommitComposition(const std::wstring& text) override;
    void CancelComposition() override;
    bool Composing() const override { return !composition_.empty(); }

    enum class Field { None, Find, Replace };
    enum class Button { None, ToggleReplace, Regex, Prev, Next,
                        ReplaceOne, ReplaceAll, Close };

    // Layout queries shared with hit-testing; public so tests can click the
    // exact rect a button or input occupies instead of guessing pixel offsets.
    wui::Rect ButtonRect(Button button) const;
    wui::Rect FieldRect(Field field) const;
    float CardHeight() const { return state_->findTab == 1 ? 74.0f : 40.0f; }
    float CardWidth() const { return 560.0f; }

    // Called with the source line of the newly focused hit after 查找 / 上一个 /
    // 下一个 moves the caret, so the editor and preview can scroll it into view.
    std::function<void(size_t)> OnRevealLine;

private:
    void SearchNext(bool forward);
    void CommitSearch();
    Button Hit(const wui::Point& p) const;
    // Replace input only exists while the second row is unfolded (findTab == 1).
    Field ActiveField() const {
        return activeField_ == Field::Replace && state_->findTab == 1 ? Field::Replace
                                                                     : Field::Find;
    }
    float TextInset(Field field) const { (void)field; return 28.0f; }
    float CounterReserve() const;
    std::wstring& ActiveText();
    void SyncFieldState() const;
    size_t IndexAtX(Field field, const std::wstring& text, float x) const;
    void EraseSelection();
    void InsertAtCaret(const std::wstring& text);

    std::shared_ptr<AppState> state_;
    std::wstring composition_;
    Field activeField_ = Field::Find;
    mutable size_t caretPos_ = 0;   // index into the active field text
    mutable size_t selAnchor_ = 0;  // == caretPos_ when nothing is selected
    mutable Field lastField_ = Field::None;
    mutable int lastTab_ = -1;
    bool dragging_ = false;
    Button hoverButton_ = Button::None;
};

// ---------------------------------------------------------------------------
// About card: logo, product name, version, then the description. It is an overlay
// layer rather than wui::MakeDialogLayer because the framework dialog draws text
// only, and this card IS its logo. Escape / Enter / 确定 close it.
// ---------------------------------------------------------------------------
class AboutLayer final : public wui::OverlayLayer {
public:
    // Background update check shown on the update row of the card.
    enum class UpdateState { Checking, UpToDate, Available, Failed };
    explicit AboutLayer(std::wstring version);

    // Applies the result of an update check. Available also carries the remote
    // version text and the download URL that "下载更新" opens in the browser.
    void SetUpdateState(UpdateState state, std::wstring version = {},
                        std::wstring downloadUrl = {});
    UpdateState GetUpdateState() const { return updateState_; }

    wui::Rect Bounds() const override { return bounds_; }
    void SetBounds(const wui::Rect& bounds) { bounds_ = bounds; }
    void Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    bool OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool Active() const override { return active_; }
    bool LightDismiss() const override { return false; }

    // Set by the host so the card stays headless-testable; clicking the
    // website line opens the site and clicking "下载更新" opens the download
    // URL, neither closes the overlay.
    std::function<void()> OnOpenWebsite;
    std::function<void(const std::wstring&)> OnDownloadUpdate;

private:
    wui::Rect Card() const;
    wui::Rect ButtonRect() const;
    wui::Rect WebsiteRect() const;
    wui::Rect UpdateButtonRect() const;

    std::wstring version_;
    wui::Rect bounds_{};
    bool active_ = true;
    bool hoverButton_ = false;
    bool pressedButton_ = false;
    bool hoverWebsite_ = false;
    bool pressedWebsite_ = false;
    bool hoverUpdate_ = false;
    bool pressedUpdate_ = false;
    UpdateState updateState_ = UpdateState::Checking;
    std::wstring updateVersion_;
    std::wstring downloadUrl_;
    std::shared_ptr<const wui::Bitmap> logo_;
    bool logoTried_ = false;
};

// ---------------------------------------------------------------------------
// Help card: structured two-column reference (shortcuts or Markdown syntax) so
// the examples line up regardless of the UI font. Body text is selectable with
// the mouse and Ctrl+C / 复制所选 copies the selected range, not the whole page.
// ---------------------------------------------------------------------------
class HelpLayer final : public wui::OverlayLayer {
public:
    enum class Page { Shortcuts, Syntax };
    explicit HelpLayer(Page page);

    wui::Rect Bounds() const override { return bounds_; }
    void SetBounds(const wui::Rect& bounds) { bounds_ = bounds; }
    void Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    bool OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool Active() const override { return active_; }
    bool LightDismiss() const override { return false; }

    // Plain-text form of the current selection (empty when nothing is selected).
    std::wstring SelectedText() const;

private:
    struct SelPos {
        size_t line = 0;
        size_t ch = 0;
    };
    struct LineBox {
        std::wstring text;
        float x = 0.0f;
        float y = 0.0f;
        float h = 18.0f;
        float fontSize = 12.5f;
        int weight = 0;
        bool mono = false;
        wui::Token token = wui::Token::TextPrimary;
    };
    struct LabelBox {
        std::wstring text;
        float x = 0.0f;
        float y = 0.0f;
        float h = 18.0f;
    };
    struct Layout {
        std::vector<LabelBox> labels;
        std::vector<LineBox> lines;
        float rule2Y = 0.0f;
    };

    wui::Rect Card() const;
    wui::Rect CopyRect() const;
    wui::Rect CloseRect() const;
    Layout BuildLayout() const;
    SelPos PosAt(const wui::Point& p, const Layout& layout) const;
    float CharX(const LineBox& line, size_t ch) const;
    bool HasSelection() const;
    void CopySelection();
    void ClearSelection();

    Page page_;
    wui::Rect bounds_{};
    bool active_ = true;
    bool hoverCopy_ = false;
    bool pressedCopy_ = false;
    bool hoverClose_ = false;
    bool pressedClose_ = false;
    bool copied_ = false;
    bool selecting_ = false;
    SelPos anchor_{};
    SelPos focus_{};
};

// ---------------------------------------------------------------------------
// Welcome page: centred Jmark landing view shown when no document is open.
// ---------------------------------------------------------------------------
struct WelcomeRecent {
    std::wstring name;
    std::wstring path;
};

class WelcomeWidget final : public wui::Widget {
public:
    explicit WelcomeWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;

    void SetRecent(std::vector<WelcomeRecent> recent);
    std::function<void()> OnNew;
    std::function<void()> OnOpen;
    std::function<void()> OnDemo;
    std::function<void(const std::wstring&)> OnRecent;

private:
    struct Hit { int kind = 0; size_t index = 0; };
    Hit HitAt(const wui::Point& p) const;
    std::shared_ptr<AppState> state_;
    std::vector<WelcomeRecent> recent_;
    std::vector<wui::Rect> buttonRects_;
    std::vector<wui::Rect> recentRects_;
    int hover_ = -1;
    int pressed_ = -1;
};

// ---------------------------------------------------------------------------
// Tab strip: one tab per open document, with close buttons and a new-tab button.
// ---------------------------------------------------------------------------
class TabBarWidget final : public wui::Widget {
public:
    explicit TabBarWidget(std::shared_ptr<AppState> state);
    struct Tab { std::wstring title; bool dirty = false; std::wstring path; };
    void SetTabs(std::vector<Tab> tabs, size_t active);
    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    void OnPointerLeave() override;
    bool Focusable() const override { return false; }
    bool IsInteractive(float x, float y) const;

    std::function<void(size_t)> OnTabSelected;
    std::function<void(size_t)> OnTabClosed;
    std::function<void()> OnNewTab;
    // Right-click on a tab: index + anchor in window space.
    std::function<void(int, wui::Point)> OnTabContextMenu;
    void OnContextMenu(const wui::Point& p);
    // Pointer entered/left a tab: index + window-space anchor at the tab's foot.
    // index == -1 means no tab is hovered. Used for the full-path tooltip.
    std::function<void(int, wui::Point)> OnTabHover;
    std::function<void()> OnSidebarToggle;

private:
    float TabWidth(size_t i) const;
    wui::Rect PlusRect() const; // new-tab button, parked after the last tab
    int Hit(float x, float y) const; // 1000+i select, 2000+i close, 3000 new, 3001 sidebar
    std::shared_ptr<AppState> state_;
    std::vector<Tab> tabs_;
    size_t active_ = 0;
    int hover_ = -1;
    int hoverTab_ = -1;
    int pressed_ = -1;
};

// ---------------------------------------------------------------------------
// Left sidebar: file tree rooted at the active file's directory, plus outline.
// ---------------------------------------------------------------------------
class SidebarWidget final : public wui::Widget {
public:
    explicit SidebarWidget(std::shared_ptr<AppState> state);
    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    void OnPointerLeave() override;
    bool OnPointerWheel(float deltaLines) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool OnChar(wchar_t ch) override;
    bool Focusable() const override { return inlineEdit_.active; }
    wui::CompositionCaret ImeCaret() const override;
    void SetComposition(const std::wstring& text) override;
    void CommitComposition(const std::wstring& text) override;
    void CancelComposition() override;
    bool Composing() const override { return !inlineEdit_.composition.empty(); }
    bool IsInteractive(float x, float y) const;

    void SetRoot(const std::wstring& dir);
    void Refresh(); // re-reads the current root, e.g. after a file was created
    const std::wstring& Root() const { return root_; }
    void OnContextMenu(const wui::Point& p);

    // Inline (in-place) rename / new-folder editing inside the tree.
    void BeginRename(const std::wstring& path);
    void BeginCreateFolder(const std::wstring& parentDir);
    void FinishInlineEdit(bool commit);
    bool InlineEditing() const { return inlineEdit_.active; }
    std::wstring ItemPath(size_t index) const {
        return index < items_.size() ? items_[index].path : std::wstring{};
    }

    std::function<void()> OnSidebarToggle;
    std::function<void(const std::wstring&)> OnOpenFile;
    std::function<void(const std::wstring&)> OnNewDoc;
    std::function<void(const std::wstring&)> OnRename;
    std::function<void(const std::wstring&)> OnDelete;
    std::function<void(size_t)> OnOutlineJump;
    // Right-click on the "目录" tab or empty tree area: window-space anchor.
    std::function<void(wui::Point)> OnFolderContextMenu;
    std::function<void(const std::wstring&, wui::Point)> OnContextMenuRequest;
    // Hover on a tree row reports its full path + window-space anchor, -1 clears.
    std::function<void(int, wui::Point)> OnItemHover;
    // Applies an inline edit: parentDir, oldName (empty for create), newName, isDir.
    // Returns true on success; false keeps the editor open for correction.
    std::function<bool(const std::wstring&, const std::wstring&,
                       const std::wstring&, bool)> OnInlineCommit;

private:
    struct Item {
        std::wstring path;
        std::wstring name;
        int depth = 0;
        bool dir = false;
        bool expanded = false;
    };
    struct InlineEdit {
        bool active = false;
        bool creating = false;
        bool isDir = false;
        std::wstring path;      // existing item path, or parent dir when creating
        std::wstring name;      // original name (empty when creating)
        std::wstring text;      // live edit buffer
        std::wstring composition;
        size_t caret = 0;
        size_t selAnchor = 0;
        size_t row = 0; // index into items_
    };
    void Rebuild();
    wui::Rect InlineRect(size_t row) const;
    void EraseInlineSelection();
    void InsertAtInlineCaret(const std::wstring& s);
    // Outline rows are collected incrementally with the parser so painting and
    // hit-testing an outline over a 100 MB file do not walk every block.
    struct OutlineEntry {
        size_t block = 0;
        int level = 0;
    };
    void EnsureOutline() const;
    mutable std::vector<OutlineEntry> outline_;
    mutable uint64_t outlineRevision_ = ~0ull;
    mutable size_t outlineBlocks_ = 0;
    int Hit(float x, float y) const; // 0 files, 1 outline, 2 new, 3 toggle, 100+i item
    std::shared_ptr<AppState> state_;
    std::wstring root_;
    std::vector<Item> items_;
    std::unordered_set<std::wstring> collapsed_;
    int hover_ = -1;
    int pressed_ = -1;
    float scroll_ = 0.0f;
    InlineEdit inlineEdit_;
};

// ---------------------------------------------------------------------------
// Root: manual layout. Also answers the host's caption query.
// ---------------------------------------------------------------------------
class RootWidget final : public wui::Widget {
public:
    RootWidget(std::shared_ptr<AppState> state, std::shared_ptr<TitleBarWidget> title,
               std::shared_ptr<ToolBarWidget> tools, std::shared_ptr<SourceEditorWidget> source,
               std::shared_ptr<PreviewWidget> preview, std::shared_ptr<SplitterWidget> splitter,
               std::shared_ptr<StatusBarWidget> status, std::shared_ptr<FindBarWidget> find,
               std::shared_ptr<WelcomeWidget> welcome, std::shared_ptr<TabBarWidget> tabs,
               std::shared_ptr<SidebarWidget> sidebar);

    void OnPaint(wui::PaintCtx&, const wui::ThemePalette&) override {}
    wui::Size Measure(const wui::Size& available) override;
    void Arrange(const wui::Rect& rect) override;
    // This root places its regions from AppState (sidebar open, find strip, mode,
    // split ratio), none of which is a widget property -- so nothing in the tree is
    // invalidated when the model changes. Opting out of the layout cache is what makes
    // those toggles repaint AND re-arrange on the same frame; the children still use
    // their own arrangement caches, so an idle frame stays cheap.
    bool LayoutCacheUsable() const override { return false; }
    bool IsCaptionPoint(float x, float y) const;

private:
    std::shared_ptr<AppState> state_;
    std::shared_ptr<TitleBarWidget> title_;
    std::shared_ptr<ToolBarWidget> tools_;
    std::shared_ptr<SourceEditorWidget> source_;
    std::shared_ptr<PreviewWidget> preview_;
    std::shared_ptr<SplitterWidget> splitter_;
    std::shared_ptr<StatusBarWidget> status_;
    std::shared_ptr<FindBarWidget> find_;
    std::shared_ptr<WelcomeWidget> welcome_;
    std::shared_ptr<TabBarWidget> tabs_;
    std::shared_ptr<SidebarWidget> sidebar_;
    wui::Size available_{};
};

} // namespace jrim
