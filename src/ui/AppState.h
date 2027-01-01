// SPDX-License-Identifier: MIT
#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Buffer.h"
#include "Layout.h"
#include "Model.h"
#include "Parser.h"
#include "Theme.h"

namespace jrim {

enum class Mode : unsigned char { Source, Split, Preview };

// Markdown formatting / insertion commands bound to keyboard shortcuts. Every
// command edits the buffer through EditAt() so undo, find offsets, dirty state
// and incremental parsing stay in sync with typing.
enum class FormatCommand : unsigned char {
    Bold, Italic, InlineCode, Strike, Highlight, InlineMath,
    Link, Image, ClearFormat,
    Heading1, Heading2, Heading3, Heading4, Heading5, Heading6, Paragraph,
    HeadingUp, HeadingDown,
    InsertTable, InsertCode, InsertMath, InsertQuote,
    InsertOrderedList, InsertBulletList, InsertTaskList,
    Indent, Outdent,
};

enum class Command : unsigned char {
    New, Open, OpenFolder, Save, SaveAs, Exit,
    ModeSource, ModeSplit, ModePreview,
    Theme, Help,
    ExportPdf, // 追加在末尾，保持 ModeSource..ModePreview 连续值不变
    ExportDocx,
};

struct EditOp {
    size_t offset = 0;
    std::string removed;
    std::string inserted;
    size_t caretBefore = 0;
    size_t caretAfter = 0;
    std::chrono::steady_clock::time_point time{};
};

// Everything that belongs to one editor tab. Theme and window state are global.
struct DocSnapshot {
    // Shares chunks with the live buffer (copy-on-write), so switching tabs or
    // auto-saving no longer duplicates the document text.
    std::shared_ptr<const BufferSnapshot> text;
    // Content at the last explicit save/open. Auto-save never changes this;
    // "关闭且不保存" writes this snapshot back over the file.
    std::shared_ptr<const BufferSnapshot> baseline;
    std::wstring filePath;
    std::wstring fileName = L"未命名.md";
    bool dirty = false;
    Mode mode = Mode::Split;
    float splitRatio = 0.52f;
    float sourceScroll = 0.0f;
    float previewScroll = 0.0f;
    bool scrollSync = true;
    size_t caret = 0;
    size_t selAnchor = static_cast<size_t>(-1);
    int caretColumn = 0;
    bool findOpen = false;
    std::wstring findText;
    std::wstring replaceText;
    bool findRegex = false;
    int findTab = 0; // 0 = 查找行, 1 = 展开替换行
    size_t findHit = 0;
    size_t findPos = 0;
    size_t findMatchCount = 0;
    std::vector<std::pair<size_t, size_t>> findMatches;
    std::vector<std::pair<size_t, size_t>> findMarks;
    size_t tableBlock = 0;
    size_t tableRow = 0;
    size_t tableCol = 0;
    size_t activeVerbatim = static_cast<size_t>(-1);
    // Explicit open/closed state of <details> groups, keyed by opening line.
    // Stored on the snapshot so switching tabs keeps what the user expanded.
    std::unordered_map<size_t, bool> detailsState;
    std::vector<EditOp> undo;
    std::vector<EditOp> redo;
};

struct AppState {
    TextBuffer buffer;
    std::shared_ptr<const BufferSnapshot> baseline;
    Doc doc;
    std::unique_ptr<Parser> parser;
    RowFenwick rows;

    std::wstring filePath;
    std::wstring fileName = L"未命名.md";
    bool dirty = false;
    Theme theme = kDefaultTheme;
    Mode mode = Mode::Split;
    // View to return to when toggling off Preview / Source / Split (Typora-style
    // toggle semantics: Ctrl+E, Ctrl+/, Ctrl+Alt+\).
    Mode previousMode = Mode::Preview;
    float splitRatio = 0.52f;
    float sourceScroll = 0.0f;
    float previewScroll = 0.0f;
    bool scrollSync = true;
    bool showWelcome = false;
    bool sidebarOpen = false;
    int sidebarPage = 0; // 0 = files, 1 = outline
    bool menuExpanded = true;
    // Status bar metrics cycle on clicking the bottom-left 源码/预览 chip:
    // 0 = collapsed, 1 = characters + frame timings, 2 = characters only.
    static constexpr int kStatusMetricsCollapsed = 0;
    static constexpr int kStatusMetricsFull = 1;
    static constexpr int kStatusMetricsCharsOnly = 2;
    int statusMetricsLevel = kStatusMetricsCharsOnly;
    // Ctrl + wheel zoom for the source editor and the preview. Global (not per
    // tab) so switching documents does not change the reading size.
    float fontScale = 1.0f;

    size_t caret = 0;
    size_t selAnchor = static_cast<size_t>(-1);
    int caretColumn = 0;

    bool findOpen = false;
    std::wstring findText;
    std::wstring replaceText;
    bool findRegex = false;
    int findTab = 0; // 0 = 查找行（含标记按钮）, 1 = 展开替换行（旧标记页 2 已并入查找）
    size_t findHit = 0;       // 1-based index of current match
    size_t findPos = 0;       // byte offset of current match
    size_t findMatchCount = 0;
    std::vector<std::pair<size_t, size_t>> findMatches; // (start, length) in bytes
    std::vector<std::pair<size_t, size_t>> findMarks;   // bookmarked matches

    // Context cell of the table last hit by the preview (visual row: 0 is the
    // header, 1..N are body rows) plus the cell-range selection used by copy /
    // paste and the right-click table menu.
    size_t tableBlock = 0;
    size_t tableRow = 0;
    size_t tableCol = 0;
    bool tableSelActive = false;
    size_t tableSelBlock = 0;
    size_t tableSelRow0 = 0;
    size_t tableSelCol0 = 0;
    size_t tableSelRow1 = 0;
    size_t tableSelCol1 = 0;
    // True while the drag is selecting characters inside one cell (selAnchor /
    // caret) rather than a rectangular range of cells. Copy then uses the text
    // selection instead of serialising whole cells to TSV.
    bool tableTextSel = false;
    // What the last copy put on the clipboard. A character selection inside a
    // cell copies plain text and pastes at the caret; a cell-range selection
    // copies TSV and pastes a grid. The snapshot lets paste tell our own copy
    // from text put on the clipboard by another program.
    bool clipboardFromCells = false;
    std::wstring clipboardText;

    // Math / Mermaid block whose source is being edited in the preview. While
    // set, the block shows its source above the rendered result; clicking any
    // other block clears it so only the rendering remains.
    size_t activeVerbatim = static_cast<size_t>(-1);

    std::vector<EditOp> undo;
    std::vector<EditOp> redo;

    double openMs = 0.0;
    double parseMs = 0.0;
    double frameMs = 0.0;
    double firstFrameMs = 0.0;
    size_t parsedBlocks = 0;

    std::function<void(Command)> OnCommand;

    bool IsDark() const { return ThemeIsDark(theme); }

    void SetText(std::string text, bool resetUndo = true);
    // Installs bytes that are already BOM-free and LF-only without an
    // intermediate copy (used by the memory-mapped open path).
    void SetTextRaw(const char* data, size_t len, bool resetUndo = true);
    // Points the rollback baseline at the current buffer. Explicit Save and
    // Open call this; auto-save deliberately does not.
    void ResetBaseline();
    DocSnapshot Capture() const;
    void Restore(const DocSnapshot& snapshot);
    void EditAt(size_t offset, size_t removeLen, const std::string& insert);
    void Undo();
    void Redo();
    // Rewrites the opening fence of code block `blockIndex` to `language`
    // (empty = plain text), keeping the indentation and fence characters. The
    // edit goes through EditAt so undo, dirty state and find offsets follow;
    // returns false when the block is not code or the fence would not change.
    bool SetCodeLanguage(size_t blockIndex, const std::string& language);
    // Toggles a task list item's `[ ]` / `[x]` marker in the source buffer.
    // Goes through EditAt so undo, dirty state and find offsets follow; returns
    // false when the block is not a task or its marker is not recognised.
    bool ToggleTask(size_t blockIndex);
    // Expands / collapses the <details> group whose opening line is `startLine`
    // and rebuilds the row heights across it. False when no such group exists.
    bool ToggleDetails(size_t startLine);
    // Re-applies row heights for every line of a <details> group after its
    // open state changed.
    void RefreshDetailsRows(const Doc::DetailsGroup& group);

    bool OpenFile(const std::wstring& path);
    bool SaveFile(const std::wstring& path);

    // Rebuilds the match list for findText (plain or regex).
    void RefreshFindMatches();
    // Advances `findHit` and selects the match in the source editor.
    bool FindNext(bool forward);
    // Replaces the current match, or every match. Returns the number replaced.
    size_t ReplaceCurrent(const std::wstring& with);
    size_t ReplaceAll(const std::wstring& with);
    // Adds/removes the current match as a bookmark.
    void ToggleMark();

    // Parses a bounded prefix (or continues a previous one) and refreshes the
    // Fenwick row heights. Returns true when new blocks were materialised.
    bool ParseBudget(size_t maxLines, double maxMs);

    // Applies a Markdown format / insert command at the current caret/selection.
    void ApplyFormat(FormatCommand cmd);

    // Typora-style list editing for the live preview: Enter continues an
    // ordered/unordered/task item (incrementing its number), Backspace at the
    // start of an item drops its marker while keeping the child indentation,
    // Enter on an empty item exits the list, and indent/outdent move one list
    // level (outdenting a top-level item removes its marker). All edits go
    // through EditAt so undo, find offsets and incremental parsing follow.
    bool HandleListEnter();
    bool HandleListBackspace();
    bool HandleListIndent(bool outdent, bool topLevelOnly = false);

    void MarkDirty();

    // Source editor pitch; the preview lays text out on its own rhythm.
    static constexpr float kLineHeight = 24.0f;
    // Preview paragraph rows: 25 DIP text pitch + 7 DIP inter-block gap, tuned
    // for the 16 DIP body base. A blank line has no block, so it must use the
    // same height as an empty paragraph or typing the first character would
    // grow the row and push everything below it down.
    static constexpr float kPreviewLinePitch = 25.0f;
    static constexpr float kPreviewRowGap = 7.0f;
    static constexpr float kPreviewRowHeight = kPreviewLinePitch + kPreviewRowGap;

    static constexpr float kMinFontScale = 0.7f;
    static constexpr float kMaxFontScale = 2.5f;
    static constexpr float kFontScaleStep = 0.1f;

    float Scale(float base) const { return base * fontScale; }
    float LineHeight() const { return kLineHeight * fontScale; }
    float PreviewLinePitch() const { return kPreviewLinePitch * fontScale; }
    float PreviewRowGap() const { return kPreviewRowGap * fontScale; }
    float PreviewRowHeight() const { return PreviewLinePitch() + PreviewRowGap(); }
    // Clamps and applies a new zoom factor, rebuilding cached row heights.
    // Returns false if the scale did not change.
    bool SetFontScale(float scale);
    // `steps` is the number of mouse-wheel notches (positive = larger text).
    bool ZoomFont(float steps);
    // True when the paragraph at `blockIndex` omits its trailing gap because
    // the next lines continue it (soft break, or a single blank line before
    // another paragraph). Shared by paint and row measurement.
    bool ParagraphContinues(size_t blockIndex) const;

private:
    void ApplyText(const char* data, size_t len, bool resetUndo);
    float BlankLineHeight(size_t line, const Block* following = nullptr) const;
    void RefreshBlankRows(size_t from = 0);
    float ParagraphRowHeight(const Block& b) const;
    void ApplyBlockRowHeight(const Block& b);
    void InvalidateFrom(size_t firstLine);
    // Keeps findMatches/findMarks in step with an edit so replace/jump never
    // lands on a stale offset.
    void AdjustFindAfterEdit(size_t offset, size_t removeLen, size_t insertLen);

    size_t appliedBlocks_ = 0;
};

// Writes `snapshot` through a temporary file and renames it over `path`, so a
// failed save can never truncate the original. Returns the real result.
bool WriteTextAtomic(const std::wstring& path,
                     const std::shared_ptr<const BufferSnapshot>& snapshot);

} // namespace jrim
