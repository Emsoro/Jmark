// SPDX-License-Identifier: MIT
// Jmark unit tests.
//
// Three kinds of coverage, all headless (no window, no DWrite, no Win32 message
// loop):
//   1. document kernel  — TextBuffer, Parser/Doc, RowFenwick, Table, Highlight, Math
//   2. UI interactions  — the widgets' own hit-testing, callbacks and the state they
//                         are supposed to mutate (a "click" here is the same call the
//                         host makes after WM_LBUTTONDOWN)
//   3. Markdown render  — a preview paint into RecordingPaintContext, so a regression
//                         in layout/drawing shows up as missing draw operations
#include "TestHarness.h"

#include <windows.h>
#undef DrawText
#undef CreateWindow
#undef GetMessage

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include <tinyxml2.h>

#include "AppState.h"
#include "Buffer.h"
#include "Demo.h"
#include "DocxExport.h"
#include "Highlight.h"
#include "Layout.h"
#include "MathRender.h"
#include "MicroTexWin32.h"
#include "Mermaid.h"
#include "Model.h"
#include "Parser.h"
#include "PdfPagination.h"
#include "FileAssoc.h"
#include "FolderOps.h"
#include "Persist.h"
#include "Shortcuts.h"
#include "SlashMenu.h"
#include "SoftwareRender.h"
#include "Table.h"
#include "UpdateCheck.h"
#include "TextInput.h"
#include "Theme.h"
#include "ThemePicker.h"
#include "Widgets.h"

using namespace jrim;
namespace fs = std::filesystem;

namespace test {

int RunAll(const char* filter) {
    int failures = 0;
    int run = 0;
    for (auto& c : All()) {
        if (filter && *filter && c.name.find(filter) == std::string::npos) continue;
        CurrentTest() = c.name.c_str();
        const int before = FailureCount();
        ++run;
        try {
            c.fn();
        } catch (const std::exception& e) {
            Fail(__FILE__, __LINE__, std::string("exception: ") + e.what());
        }
        if (FailureCount() != before) ++failures;
        std::printf("%s %s\n", FailureCount() != before ? "[FAIL]" : "[ ok ]", c.name.c_str());
    }
    std::printf("\n%d/%d tests passed (%d failed)\n", run - failures, run, failures);
    return failures;
}

} // namespace test

namespace {

// ---------------------------------------------------------------------------
// Fixtures
// ---------------------------------------------------------------------------
wui::FakeTextService g_fakeText;

class FakeClipboard final : public wui::IClipboardService {
public:
    std::wstring GetText() override { return text_; }
    bool SetText(const std::wstring& text) override {
        text_ = text;
        return true;
    }
    void Clear() { text_.clear(); }

private:
    std::wstring text_;
} g_fakeClipboard;

// Like the fake service, but any run shorter than a whole word measures 40% wider,
// the way a glyph (or a short run) can land on a different font fallback than the
// same glyph inside the full word.
class NonAdditiveTextService final : public wui::ITextService {
public:
    wui::Size Measure(const std::wstring& text, float fontSize, int weight,
                      const std::wstring&, bool italic = false) override {
        float units = 0;
        for (wchar_t c : text) units += (c >= 0x2E80) ? 2.0f : 1.0f;
        float w = units * fontSize * 0.55f;
        if (text.size() < 5) w *= 1.4f;
        return wui::Size{w, fontSize * 1.33f};
    }
    float LineHeight(float fontSize, const std::wstring&) override {
        return fontSize * 1.33f;
    }
} g_nonAdditiveText;

// Widget layout measures text, and Ctrl+C goes through the clipboard, so both
// services have to be installed before any widget test runs.
void InstallServices() {
    wui::TextSystem::Set(&g_fakeText);
    wui::ClipboardSystem::Set(&g_fakeClipboard);
    g_fakeClipboard.Clear();
}

std::shared_ptr<AppState> MakeState(const std::string& text) {
    auto state = std::make_shared<AppState>();
    state->showWelcome = false;
    state->SetText(text);
    state->ParseBudget(10000, 500.0);
    return state;
}

bool HasBlock(const AppState& state, BlockKind kind) {
    for (const auto& b : state.doc.blocks) {
        if (b.kind == kind) return true;
    }
    return false;
}

const Block* FirstBlock(const AppState& state, BlockKind kind) {
    for (const auto& b : state.doc.blocks) {
        if (b.kind == kind) return &b;
    }
    return nullptr;
}

bool Contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

// The recorder writes fills as "fill x y w h rgba(...)", one per line.
std::vector<std::string> FillOps(const std::string& ops) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < ops.size()) {
        const size_t end = ops.find('\n', pos);
        const std::string line =
            ops.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (line.rfind("fill ", 0) == 0) out.push_back(line);
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    return out;
}

// Bands that only appear once a selection exists, plus the tallest of them.
void AddedFills(const std::string& plain, const std::string& selected, int* added,
                float* tallest) {
    const auto before = FillOps(plain);
    const auto after = FillOps(selected);
    *added = 0;
    *tallest = 0.0f;
    for (const auto& line : after) {
        if (std::find(before.begin(), before.end(), line) != before.end()) continue;
        ++*added;
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(line.c_str() + 5, "%f %f %f %f", &x, &y, &w, &h) != 4) continue;
        *tallest = std::max(*tallest, h);
    }
}

fs::path MakeTempDir(const char* tag) {
    static int counter = 0;
    const fs::path dir = fs::temp_directory_path() /
                         (std::string("jmark-tests-") + tag + "-" + std::to_string(++counter));
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

// A mixed document that exercises every block kind the parser produces.
const char* kSampleDoc =
    "# 一级标题\n"
    "\n"
    "普通段落，含 **粗体** 与 *斜体*。\n"
    "\n"
    "- 项目一\n"
    "- 项目二\n"
    "\n"
    "1. 第一步\n"
    "2. 第二步\n"
    "\n"
    "- [ ] 待办\n"
    "- [x] 已完成\n"
    "\n"
    "> 引用一行\n"
    "\n"
    "```cpp\n"
    "int main() { return 0; }\n"
    "```\n"
    "\n"
    "| 名称 | 值 |\n"
    "| --- | --- |\n"
    "| a | 1 |\n"
    "\n"
    "$$\n"
    "x^2 + y^2\n"
    "$$\n"
    "\n"
    "---\n";

} // namespace

// ===========================================================================
// 1. Document kernel — TextBuffer
// ===========================================================================

TEST("buffer: line count, offsets and slicing") {
    TextBuffer buffer;
    buffer.Assign("a\nbb\nccc");
    CHECK_EQ(buffer.LineCount(), 3u);
    CHECK_EQ(buffer.Size(), 8u);
    CHECK_EQ(buffer.Line(0), std::string("a"));
    CHECK_EQ(buffer.Line(1), std::string("bb"));
    CHECK_EQ(buffer.Line(2), std::string("ccc"));
    CHECK_EQ(buffer.LineStart(1), 2u);
    CHECK_EQ(buffer.LineEnd(0), 1u);
    CHECK_EQ(buffer.LineOf(0), 0u);
    CHECK_EQ(buffer.LineOf(3), 1u);
    CHECK_EQ(buffer.LineOf(5), 2u);
    CHECK_EQ(buffer.Slice(2, 2), std::string("bb"));
}

TEST("buffer: invariants across the 4 KiB chunk boundary") {
    std::string text(5000, 'a');
    text.push_back('\n');
    text.append(5000, 'b');
    TextBuffer buffer;
    buffer.Assign(text);
    CHECK_EQ(buffer.LineCount(), 2u);
    CHECK_EQ(buffer.Line(0).size(), 5000u);
    CHECK_EQ(buffer.LineOf(5001), 1u);
    // Straddles the newline: 5 'a', the newline, then 4 'b'.
    CHECK_EQ(buffer.Slice(4995, 10), std::string("aaaaa\nbbbb"));
    CHECK_EQ(buffer.Slice(0, 3), std::string("aaa"));
}

TEST("buffer: line views match copied lines across chunks and edits") {
    std::string text;
    for (int i = 0; i < 600; ++i) {
        text += "第" + std::to_string(i) + "行：**粗体**、`code`、[链接](https://example.com/" +
                std::to_string(i) + ") 与 ASCII tail";
        if (i % 11 == 0) text.append(130, 'x'); // push lines across the 4 KiB chunk edges
        text.push_back('\n');
    }
    text.push_back('z');
    TextBuffer buffer;
    buffer.AssignRange(text.data(), text.size());
    CHECK_EQ(buffer.LineCount(), 601u);

    size_t expectedChars = 0;
    for (unsigned char c : text) {
        if ((c & 0xC0) != 0x80) ++expectedChars;
    }
    CHECK_EQ(buffer.CharCount(), expectedChars);

    std::string scratch;
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t line = 0; line < buffer.LineCount(); ++line) {
            const std::string_view view = buffer.LineView(line, scratch);
            const std::string copied = buffer.Line(line);
            CHECK(view == std::string_view(copied));
        }
        // An edit between passes must not leave the line / chunk hints stale.
        buffer.Edit(buffer.Size() / 2, 0, "\n插入\n");
    }
    const std::string range = buffer.Slice(4090, 24);
    CHECK(buffer.RangeView(4090, 4114, scratch) == std::string_view(range));
}

TEST("buffer: edit only rewrites the touched chunks") {
    TextBuffer buffer;
    std::string text(20000, 'x');
    buffer.Assign(text);
    auto before = buffer.Snapshot();
    CHECK_EQ(before->size, 20000u);

    buffer.Edit(9000, 0, "XYZ");
    // The snapshot is immutable: an edit can neither move its size nor touch its chunks.
    CHECK_EQ(before->size, 20000u);
    CHECK_EQ(buffer.Size(), 20003u);
    CHECK_EQ(buffer.Slice(8998, 7), std::string("xxXYZxx"));

    auto after = buffer.Snapshot();
    // Prefix chunks are shared by pointer, not copied, which is what keeps a 100 MB
    // edit cheap; the suffix moved by 3 bytes but is the same chunk.
    CHECK(after->chunks.front() == before->chunks.front());
    CHECK(after->chunks.back() == before->chunks.back());
}

TEST("buffer: append fast path keeps the line index correct") {
    TextBuffer buffer;
    buffer.Assign("line1\n");
    buffer.Append("line2");
    CHECK_EQ(buffer.LineCount(), 2u);
    CHECK_EQ(buffer.Line(1), std::string("line2"));
    buffer.Append("\nline3\n");
    CHECK_EQ(buffer.LineCount(), 4u);
    CHECK_EQ(buffer.Line(2), std::string("line3"));
}

TEST("buffer: snapshot and restore share the text") {
    TextBuffer buffer;
    buffer.Assign("first\nsecond\n");
    auto snapshot = buffer.Snapshot();
    buffer.Clear();
    CHECK_EQ(buffer.Size(), 0u);
    buffer.Restore(snapshot);
    CHECK_EQ(buffer.Size(), 13u);
    CHECK_EQ(buffer.Line(1), std::string("second"));
    CHECK_EQ(buffer.LineCount(), 3u);
}

TEST("state: open maps LF files and normalises BOM / CRLF alike") {
    const fs::path dir = MakeTempDir("open-eol");
    const fs::path lf = dir / "lf.md";
    const fs::path crlf = dir / "crlf.md";
    {
        std::ofstream out(lf, std::ios::binary | std::ios::trunc);
        out << "行一\nabc\n";
    }
    {
        std::ofstream out(crlf, std::ios::binary | std::ios::trunc);
        out << "\xEF\xBB\xBF"
               "行一\r\nabc\r\n";
    }

    AppState mapped;
    CHECK(mapped.OpenFile(lf.wstring()));
    AppState fallback;
    CHECK(fallback.OpenFile(crlf.wstring()));

    CHECK_EQ(mapped.buffer.Size(), fallback.buffer.Size());
    CHECK_EQ(mapped.buffer.LineCount(), fallback.buffer.LineCount());
    CHECK_EQ(mapped.buffer.CharCount(), fallback.buffer.CharCount());
    CHECK_EQ(mapped.buffer.Slice(0, mapped.buffer.Size()), std::string("行一\nabc\n"));
    CHECK_EQ(fallback.buffer.Slice(0, fallback.buffer.Size()), std::string("行一\nabc\n"));
    CHECK(mapped.baseline && fallback.baseline);
    CHECK(!mapped.OpenFile((dir / "missing.md").wstring()));
}

TEST("baseline: auto-save keeps the saved text and close-discard restores it") {
    const fs::path dir = MakeTempDir("baseline-rollback");
    const fs::path path = dir / "rollback.md";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "saved\n";
    }

    AppState state;
    CHECK(state.OpenFile(path.wstring()));
    CHECK(state.baseline);
    state.EditAt(state.buffer.Size(), 0, "unsaved\n");
    const DocSnapshot tab = state.Capture();
    CHECK(tab.baseline);
    CHECK_EQ(tab.baseline->Text(), std::string("saved\n"));

    // Auto mode writes the current text and clears `dirty`, but the rollback
    // point still belongs to the last explicit save.
    CHECK(WriteTextAtomic(tab.filePath, tab.text));
    CHECK(tab.baseline);
    CHECK_EQ(tab.baseline->Text(), std::string("saved\n"));

    // A tab switch must carry that baseline with it; the menu action then
    // writes it back over whatever auto-save put on disk.
    AppState restored;
    restored.Restore(tab);
    CHECK(restored.baseline);
    CHECK(WriteTextAtomic(restored.filePath, restored.baseline));
    AppState onDisk;
    CHECK(onDisk.OpenFile(path.wstring()));
    CHECK_EQ(onDisk.buffer.Slice(0, onDisk.buffer.Size()), std::string("saved\n"));

    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST("baseline: explicit save moves the rollback point, edits do not") {
    const fs::path dir = MakeTempDir("baseline-save");
    const fs::path path = dir / "saved.md";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "saved\n";
    }

    AppState state;
    CHECK(state.OpenFile(path.wstring()));
    state.EditAt(state.buffer.Size(), 0, "first\n");
    CHECK(state.SaveFile(path.wstring()));
    CHECK(state.baseline);
    CHECK_EQ(state.baseline->Text(), std::string("saved\nfirst\n"));

    state.EditAt(state.buffer.Size(), 0, "second\n");
    const DocSnapshot tab = state.Capture();
    CHECK_EQ(tab.baseline->Text(), std::string("saved\nfirst\n"));
    CHECK(WriteTextAtomic(tab.filePath, tab.baseline));
    AppState onDisk;
    CHECK(onDisk.OpenFile(path.wstring()));
    CHECK_EQ(onDisk.buffer.Slice(0, onDisk.buffer.Size()),
             std::string("saved\nfirst\n"));

    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST("buffer: utf-8 cursors never split a code point") {
    TextBuffer buffer;
    buffer.Assign("中文ab"); // 中 = 0..2, 文 = 3..5, a = 6, b = 7
    CHECK_EQ(buffer.NextCodePoint(0), 3u);
    CHECK_EQ(buffer.NextCodePoint(3), 6u);
    CHECK_EQ(buffer.PrevCodePoint(3), 0u);
    CHECK_EQ(buffer.PrevCodePoint(6), 3u);
    CHECK_EQ(buffer.AlignDown(1), 0u);
    CHECK_EQ(buffer.AlignDown(3), 3u);
    CHECK_EQ(buffer.AlignDown(4), 3u);
    CHECK_EQ(buffer.AlignDown(0), 0u);
    // Out of range is an explicit miss, not a synthesised newline.
    CHECK_EQ(buffer.At(buffer.Size()), '\0');
    CHECK_EQ(buffer.At(buffer.Size() + 100), '\0');
}

TEST("buffer: editable text keeps line number in step") {
    TextBuffer buffer;
    buffer.Assign("one\ntwo\nthree");
    CHECK_EQ(buffer.LineCount(), 3u);
    const size_t firstLine = buffer.Edit(3, 0, "\ninserted");
    CHECK_EQ(firstLine, 0u);
    CHECK_EQ(buffer.LineCount(), 4u);
    CHECK_EQ(buffer.Line(1), std::string("inserted"));
    CHECK_EQ(buffer.Line(2), std::string("two"));
}

TEST("buffer: find is ascii-case-insensitive and chunk aware") {
    std::string text(4090, 'x');
    text += "Needle";
    TextBuffer buffer;
    buffer.Assign(text);
    CHECK_EQ(buffer.Find(0, "needle"), 4090u);
    CHECK_EQ(buffer.Find(4091, "needle"), std::string::npos);
    CHECK_EQ(buffer.Find(0, "absent"), std::string::npos);
}

// ===========================================================================
// 2. Document kernel — parser, layout, table, highlight, math
// ===========================================================================

TEST("parser: footnote definitions become labelled blocks") {
    auto state = MakeState("正文[^a]。\n\n[^a]: 说明\n[^b]: 另一条\n");
    CHECK(HasBlock(*state, BlockKind::Footnote));
    const Block* first = FirstBlock(*state, BlockKind::Footnote);
    CHECK(first != nullptr);
    if (first) CHECK_EQ(first->label, std::string("a"));
    size_t count = 0;
    for (const auto& blk : state->doc.blocks) {
        if (blk.kind == BlockKind::Footnote) ++count;
    }
    CHECK_EQ(count, 2u);
}

TEST("parser: every block kind is recognised") {
    auto state = MakeState(kSampleDoc);
    CHECK(HasBlock(*state, BlockKind::Heading));
    CHECK(HasBlock(*state, BlockKind::Paragraph));
    CHECK(HasBlock(*state, BlockKind::Bullet));
    CHECK(HasBlock(*state, BlockKind::Ordered));
    CHECK(HasBlock(*state, BlockKind::Task));
    CHECK(HasBlock(*state, BlockKind::Quote));
    CHECK(HasBlock(*state, BlockKind::Code));
    CHECK(HasBlock(*state, BlockKind::Table));
    CHECK(HasBlock(*state, BlockKind::Math));
    CHECK(HasBlock(*state, BlockKind::HorizontalRule));

    const Block* heading = FirstBlock(*state, BlockKind::Heading);
    CHECK(heading != nullptr);
    if (heading) CHECK_EQ(heading->level, 1);

    const Block* code = FirstBlock(*state, BlockKind::Code);
    CHECK(code != nullptr);
    if (code) CHECK_EQ(code->language, std::string("cpp"));

    const Block* task = FirstBlock(*state, BlockKind::Task);
    CHECK(task != nullptr);
    if (task) {
        // "- [x] 已完成" is checked, "- [ ] 待办" is not: at least one of each exists.
        size_t done = 0;
        for (const auto& b : state->doc.blocks) {
            if (b.kind == BlockKind::Task && b.taskDone) ++done;
        }
        CHECK_EQ(done, 1u);
    }
}

TEST("parser: the budget stops at the requested line count") {
    std::string text;
    for (int i = 0; i < 200; ++i) text += "line " + std::to_string(i) + "\n";
    auto state = std::make_shared<AppState>();
    state->SetText(text);
    CHECK(state->ParseBudget(10, 100.0));
    CHECK(state->doc.scanLine >= 10u);
    CHECK(state->doc.scanLine < state->buffer.LineCount());
    CHECK(!state->parser->Done());
    // A later pass continues instead of restarting.
    state->ParseBudget(10000, 500.0);
    CHECK(state->parser->Done());
}

TEST("parser: a table block spans all of its rows") {
    auto state = MakeState("| a | b |\n| --- | --- |\n| 1 | 2 |\n| 3 | 4 |\n");
    const Block* table = FirstBlock(*state, BlockKind::Table);
    CHECK(table != nullptr);
    if (table) {
        CHECK_EQ(table->lineBegin, 0u);
        CHECK(table->lineEnd >= 4u);
    }
}

TEST("parser: indented code blocks and tab-indented list markers") {
    auto state = MakeState("    \\[\\]\n\t - baz\n");
    CHECK(HasBlock(*state, BlockKind::Code));
    CHECK(HasBlock(*state, BlockKind::Bullet));
}

TEST("parser: link reference definitions may span lines") {
    auto state = MakeState("   [foo]: \n      /url  \n           'the title'  \n\n[foo]\n");
    CHECK(HasBlock(*state, BlockKind::LinkDef));
    CHECK_EQ(state->doc.linkDefs.count(NormaliseLabel("foo")), 1u);
    if (state->doc.linkDefs.count(NormaliseLabel("foo"))) {
        CHECK_EQ(state->doc.linkDefs[NormaliseLabel("foo")], std::string("/url"));
    }
}

TEST("parser: table delimiter column count must match the header") {
    auto state = MakeState("| a | b | c |\n| --- | --- |\n| x | y | z |\n");
    CHECK(!HasBlock(*state, BlockKind::Table));
}

TEST("fenwick: resize keeps the existing row heights") {
    RowFenwick rows;
    rows.Init(10, 20.0f);
    rows.Update(0, 100.0f);
    CHECK_NEAR(rows.Total(), 100.0f + 9 * 20.0f, 0.01f);
    rows.Resize(12, 20.0f);
    CHECK_EQ(rows.Count(), 12u);
    CHECK_NEAR(rows.Prefix(1), 100.0f, 0.01f);
    CHECK_NEAR(rows.Total(), 100.0f + 11 * 20.0f, 0.01f);
    rows.Resize(5, 20.0f);
    CHECK_EQ(rows.Count(), 5u);
    CHECK_NEAR(rows.Prefix(1), 100.0f, 0.01f);
}

TEST("fenwick: rendered window covers the viewport plus overdraw") {
    RowFenwick rows;
    rows.Init(100, 20.0f);
    const VisibleWindow w = RenderedWindow(rows, 0.0f, 100.0f, 2);
    CHECK_EQ(w.first, 0u);
    CHECK_EQ(w.last, 8u); // rows 0..4 visible, +1 and +2 overdraw
    const VisibleWindow scrolled = RenderedWindow(rows, 400.0f, 100.0f, 2);
    CHECK_EQ(scrolled.first, 18u); // row 20 minus overdraw
    CHECK(scrolled.last > scrolled.first);
    CHECK(scrolled.last <= 100u);
}

TEST("table: markdown round trip and edits") {
    const std::string md = "| 名称 | 值 |\n| --- | --- |\n| a | 1 |\n";
    TableData table = ParseTable(md);
    CHECK_EQ(table.header.size(), 2u);
    CHECK_EQ(table.rows.size(), 1u);
    CHECK_EQ(table.header[0], std::wstring(L"名称"));
    CHECK_EQ(table.rows[0][1], std::wstring(L"1"));

    const std::string again = SerializeTable(table);
    CHECK(Contains(again, "| 名称 | 值 |"));
    TableData reparsed = ParseTable(again);
    CHECK_EQ(reparsed.header.size(), table.header.size());
    CHECK_EQ(reparsed.rows.size(), table.rows.size());

    InsertRow(table, 0, false); // below the first data row
    CHECK_EQ(table.rows.size(), 2u);
    InsertColumn(table, 1, true);
    CHECK_EQ(table.header.size(), 3u);
    CHECK_EQ(table.rows[0].size(), 3u);
    DeleteColumn(table, 1);
    CHECK_EQ(table.header.size(), 2u);
    SetColumnAlignment(table, 1, 1);
    CHECK_EQ(table.align.size(), 2u);
    if (table.align.size() == 2u) CHECK_EQ(table.align[1], 1);
}

TEST("table: escaped pipes stay in cells and code spans") {
    const std::string md =
        "| a | b |\n| --- | --- |\n| x \\| y | `p\\|q` |\n";
    const TableData table = ParseTable(md);
    CHECK_EQ(table.rows.size(), 1u);
    if (table.rows.size() == 1u && table.rows[0].size() == 2u) {
        CHECK_EQ(table.rows[0][0], std::wstring(L"x \\| y"));
        CHECK_EQ(table.rows[0][1], std::wstring(L"`p|q`"));
    }
}

TEST("table: cell range copy, paste and clear use TSV") {
    TableData table = ParseTable(
        "| 甲 | 乙 | 丙 |\n"
        "| --- | --- | --- |\n"
        "| 1 | 2 | 3 |\n"
        "| 4 | 5 | 6 |\n");
    // Copying one body row yields tab-separated cells in visual order.
    CHECK_EQ(TableRangeToTsv(table, {1, 0, 1, 2}), std::wstring(L"1\t2\t3"));
    // Header participates as visual row 0; reversed corners normalize.
    CHECK_EQ(TableRangeToTsv(table, {0, 1, 0, 0}), std::wstring(L"甲\t乙"));

    // Paste the copied row into the second body row's first cell.
    const TableCellRange pasted = PasteTableTsv(table, 2, 0, L"1\t2\t3");
    CHECK_EQ(pasted.row0, 2u);
    CHECK_EQ(pasted.row1, 2u);
    CHECK_EQ(pasted.col1, 2u);
    CHECK_EQ(table.rows[1][0], std::wstring(L"1"));
    CHECK_EQ(table.rows[1][2], std::wstring(L"3"));

    // A larger grid grows the table: new columns and body rows are appended.
    const TableCellRange grown = PasteTableTsv(table, 2, 2, L"a\tb\nc\td\n");
    CHECK_EQ(grown.col1, 3u);
    CHECK_EQ(grown.row1, 3u);
    CHECK_EQ(table.header.size(), 4u);
    CHECK_EQ(table.rows.size(), 3u);
    CHECK_EQ(table.rows[1][3], std::wstring(L"b"));
    CHECK_EQ(table.rows[2][2], std::wstring(L"c"));
    CHECK_EQ(table.rows[2][3], std::wstring(L"d"));

    ClearTableRange(table, {1, 0, 1, 1});
    CHECK(table.rows[0][0].empty());
    CHECK(table.rows[0][1].empty());
    CHECK_EQ(table.rows[0][2], std::wstring(L"3"));
}

TEST("highlight: keywords, numbers and multi-line block comments") {
    bool inBlock = false;
    // "return" is a keyword; "int" is classified as a type, which is a separate kind.
    const std::vector<Tok> line = HighlightLine(L"return 42; /* open", Lang::Cpp, inBlock);
    CHECK(inBlock);
    bool sawKeyword = false;
    bool sawNumber = false;
    for (const auto& t : line) {
        if (t.kind == TokKind::Keyword) sawKeyword = true;
        if (t.kind == TokKind::Number) sawNumber = true;
    }
    CHECK(sawKeyword);
    CHECK(sawNumber);

    bool typeBlock = false;
    bool sawType = false;
    for (const auto& t : HighlightLine(L"int x;", Lang::Cpp, typeBlock)) {
        if (t.kind == TokKind::Type) sawType = true;
    }
    CHECK(sawType);

    const std::vector<Tok> closed = HighlightLine(L"still comment */ return 0;", Lang::Cpp, inBlock);
    CHECK(!inBlock);
    bool sawKeywordAfter = false;
    for (const auto& t : closed) {
        if (t.kind == TokKind::Keyword) sawKeywordAfter = true;
    }
    CHECK(sawKeywordAfter);
    CHECK(LangFromString("cpp") == Lang::Cpp);
    CHECK(LangFromString("json") == Lang::Json);
    CHECK(LangFromString("echarts") == Lang::Json);
    CHECK(LangFromString("unknown-lang") == Lang::None);
    bool jsonInBlock = false;
    bool sawString = false;
    bool sawJsonNumber = false;
    for (const auto& t : HighlightLine(L"{\"data\":[820,true,null]}", Lang::Json, jsonInBlock)) {
        if (t.kind == TokKind::String) sawString = true;
        if (t.kind == TokKind::Number) sawJsonNumber = true;
    }
    CHECK(sawString);
    CHECK(sawJsonNumber);
}

TEST("math: latex subset becomes unicode text") {
    const std::wstring greek = MathToDisplay(L"\\alpha + \\beta");
    CHECK(greek.find(L"α") != std::wstring::npos);
    CHECK(greek.find(L"β") != std::wstring::npos);
    CHECK(greek.find(L'\\') == std::wstring::npos);
    const std::wstring fraction = MathToDisplay(L"\\frac{1}{2}");
    CHECK(fraction.find(L'1') != std::wstring::npos);
    CHECK(fraction.find(L'2') != std::wstring::npos);
}

TEST("math: fractions, roots and scripts render common syntax readably") {
    CHECK_EQ(MathToDisplay(L"\\frac{1}{2}"), std::wstring(L"1/2"));
    CHECK_EQ(MathToDisplay(L"\\frac{a+b}{c}"), std::wstring(L"(a+b)/c"));
    CHECK_EQ(MathToDisplay(L"\\dfrac{x}{y}"), std::wstring(L"x/y"));

    CHECK_EQ(MathToDisplay(L"\\sqrt{x}"), std::wstring(L"√x"));
    CHECK_EQ(MathToDisplay(L"\\sqrt{x+1}"), std::wstring(L"√(x+1)"));
    CHECK_EQ(MathToDisplay(L"\\sqrt[3]{x}"), std::wstring(L"³√x"));
    CHECK_EQ(MathToDisplay(L"\\sqrt[n]{a+b}"), std::wstring(L"ⁿ√(a+b)"));

    CHECK_EQ(MathToDisplay(L"x^2 + y^{n+1}"), std::wstring(L"x² + yⁿ⁺¹"));
    CHECK_EQ(MathToDisplay(L"x_1 + a_{ij}"), std::wstring(L"x₁ + aᵢⱼ"));
    CHECK_EQ(MathToDisplay(L"\\sum_{i=1}^{n} a_i"),
             std::wstring(L"∑ᵢ₌₁ⁿ aᵢ"));
    CHECK_EQ(MathToDisplay(L"\\int_0^1 x^2 dx"), std::wstring(L"∫₀¹ x² dx"));
    CHECK_EQ(MathToDisplay(L"30^\\circ"), std::wstring(L"30°"));
    // Unmappable script content must stay unambiguous instead of merging into
    // the base text.
    CHECK_EQ(MathToDisplay(L"x^{q}"), std::wstring(L"x^q"));
    CHECK_EQ(MathToDisplay(L"x^{qw}"), std::wstring(L"x^(qw)"));
}

TEST("math: delimiters, accents, spacing and text commands") {
    CHECK_EQ(MathToDisplay(L"\\left( \\frac{a}{b} \\right)"), std::wstring(L"( a/b )"));
    CHECK_EQ(MathToDisplay(L"\\left. x \\right|"), std::wstring(L"x |"));
    CHECK_EQ(MathToDisplay(L"\\{x\\}"), std::wstring(L"{x}"));
    CHECK_EQ(MathToDisplay(L"100\\%"), std::wstring(L"100%"));

    CHECK_EQ(MathToDisplay(L"a\\,b"), std::wstring(L"a\u2009b"));
    CHECK_EQ(MathToDisplay(L"a \\quad b"), std::wstring(L"a \u2003 b"));

    CHECK_EQ(MathToDisplay(L"\\hat{x}"), std::wstring(L"x\u0302"));
    CHECK_EQ(MathToDisplay(L"\\bar{x}"), std::wstring(L"x\u0304"));
    CHECK_EQ(MathToDisplay(L"\\vec{v}"), std::wstring(L"v\u20D7"));
    CHECK_EQ(MathToDisplay(L"\\overline{AB}"), std::wstring(L"A\u0305B\u0305"));

    CHECK_EQ(MathToDisplay(L"\\text{if}"), std::wstring(L"if"));
    CHECK_EQ(MathToDisplay(L"\\operatorname{argmax}"), std::wstring(L"argmax"));
    CHECK_EQ(MathToDisplay(L"\\binom{n}{k}"), std::wstring(L"C(n,k)"));
    CHECK_EQ(MathToDisplay(L"\\mathbb{R}^n"), std::wstring(L"ℝⁿ"));
    CHECK_EQ(MathToDisplay(L"\\not="), std::wstring(L"≠"));
    CHECK_EQ(MathToDisplay(L"\\not\\in"), std::wstring(L"∉"));
    CHECK_EQ(MathToDisplay(L"\\boxed{x+1}"), std::wstring(L"[x+1]"));
    CHECK_EQ(MathToDisplay(L"\\tag{1}"), std::wstring(L"(1)"));
    // Unknown macros still degrade to their bare name (never a backslash).
    CHECK_EQ(MathToDisplay(L"\\foo"), std::wstring(L"foo"));

    const std::wstring limit = MathToDisplay(L"\\lim_{x \\to 0} \\frac{\\sin x}{x}");
    CHECK(limit.find(L"lim") == 0);
    CHECK(Contains(wui::WideToUtf8(limit), "sin x"));
    CHECK(limit.find(L'\\') == std::wstring::npos);
}

TEST("math: environments stack rows and strip alignment markers") {
    CHECK_EQ(MathToDisplay(L"\\begin{aligned} a &= b + c \\\\ d &= e - f \\end{aligned}"),
             std::wstring(L"a = b + c\nd = e - f"));
    CHECK_EQ(MathToDisplay(L"\\begin{aligned} a &= b + c \\\\ d &= e - f \\end{aligned}", false),
             std::wstring(L"a = b + c ; d = e - f"));
    CHECK_EQ(MathToDisplay(L"\\begin{cases} x & x > 0 \\\\ -x & x \\le 0 \\end{cases}"),
             std::wstring(L"⎧ x  x > 0\n⎩ -x  x ≤ 0"));
    CHECK_EQ(MathToDisplay(L"\\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}"),
             std::wstring(L"( a  b )\n( c  d )"));
    CHECK_EQ(MathToDisplay(L"\\begin{bmatrix} 1 & 0 \\\\ 0 & 1 \\end{bmatrix}"),
             std::wstring(L"[ 1  0 ]\n[ 0  1 ]"));
}

TEST("math: microtex typesets a formula into an antialiased bitmap") {
    CHECK(jrim::MathEngineReady());
    jrim::MathBitmap image;
    CHECK(jrim::RenderMathBitmap(L"\\frac{a}{b} + \\sqrt{x^2 + y^2}", 40.0f, 0xFF202020u, image));
    CHECK(image.bitmap.Valid());
    CHECK(image.width > 20.0f);
    CHECK(image.height > 15.0f);
    CHECK(image.baseline > 0.0f && image.baseline < image.height);
    // The formula has ink, and the corners stay transparent: the raster is a
    // glyph mask, not a filled rectangle.
    size_t inked = 0;
    for (uint32_t p : image.bitmap.pixels) {
        if ((p >> 24) != 0) ++inked;
    }
    CHECK(inked > 50);
    CHECK(((image.bitmap.pixels.front() >> 24) & 0xFF) == 0);
    // A tall fraction must be taller than a plain letter at the same size.
    jrim::MathBitmap flat;
    CHECK(jrim::RenderMathBitmap(L"x", 40.0f, 0xFF202020u, flat));
    CHECK(flat.bitmap.Valid());
    CHECK(image.height > flat.height);
    // Empty source is a no-op, not a crash.
    jrim::MathBitmap empty;
    CHECK(!jrim::RenderMathBitmap(L"", 40.0f, 0xFF202020u, empty));
    // PaintMath keeps its text fallback for callers that hand it an unresolved
    // theme token (the bitmap cache needs real pixels to rasterize with).
    wui::RecordingPaintContext recorder;
    jrim::PaintMath(recorder, L"x^2", wui::Rect{0.0f, 0.0f, 200.0f, 40.0f},
                    wui::Color{0.0f, 0.0f, 0.0f, 1.0f, wui::Token::TextPrimary}, 16.0f, true);
    CHECK(Contains(recorder.Text(), "x\u00b2"));
    CHECK(!Contains(recorder.Text(), "bitmap "));
}

TEST("preview render: aligned math block paints one typeset bitmap") {
    InstallServices();
    auto state = MakeState(
        "$$\n"
        "\\begin{aligned}\n"
        "a &= b + c \\\\\n"
        "d &= e - f\n"
        "\\end{aligned}\n"
        "$$\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    wui::RecordingPaintContext recorder;
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    const std::string& ops = recorder.Text();
    // MicroTeX typesets the whole environment (both rows, the fraction-free
    // alignment) into a single bitmap; the raw LaTeX never reaches the painter.
    CHECK(Contains(ops, "bitmap "));
    CHECK(!Contains(ops, "aligned"));
    CHECK(!Contains(ops, "begin"));
}

// ===========================================================================
// 3. UI interactions — layout, tabs, sidebar, editor, find, title bar
// ===========================================================================

namespace {

// Builds the real RootWidget with every real child, so layout tests exercise the
// production arrange path (including its cache opt-out).
struct RootFixture {
    std::shared_ptr<AppState> state;
    std::shared_ptr<TitleBarWidget> title;
    std::shared_ptr<ToolBarWidget> tools;
    std::shared_ptr<SourceEditorWidget> source;
    std::shared_ptr<PreviewWidget> preview;
    std::shared_ptr<SplitterWidget> splitter;
    std::shared_ptr<StatusBarWidget> status;
    std::shared_ptr<FindBarWidget> find;
    std::shared_ptr<WelcomeWidget> welcome;
    std::shared_ptr<TabBarWidget> tabs;
    std::shared_ptr<SidebarWidget> sidebar;
    std::unique_ptr<RootWidget> root;

    explicit RootFixture(const std::string& text) {
        InstallServices();
        state = MakeState(text);
        title = std::make_shared<TitleBarWidget>(state);
        tools = std::make_shared<ToolBarWidget>(state);
        source = std::make_shared<SourceEditorWidget>(state);
        preview = std::make_shared<PreviewWidget>(state);
        splitter = std::make_shared<SplitterWidget>(state);
        status = std::make_shared<StatusBarWidget>(state);
        find = std::make_shared<FindBarWidget>(state);
        welcome = std::make_shared<WelcomeWidget>(state);
        tabs = std::make_shared<TabBarWidget>(state);
        sidebar = std::make_shared<SidebarWidget>(state);
        root = std::make_unique<RootWidget>(state, title, tools, source, preview, splitter, status,
                                            find, welcome, tabs, sidebar);
    }

    void Layout(float w, float h) { root->ForceLayout(wui::Size{w, h}); }
};

} // namespace

TEST("root layout: sidebar toggle applies on an unchanged window size") {
    RootFixture ui(kSampleDoc);
    ui.state->sidebarOpen = false;
    ui.Layout(1000.0f, 700.0f);
    CHECK_EQ(ui.sidebar->Bounds().w, 0.0f);
    CHECK_EQ(ui.tabs->Bounds().w, 1000.0f - 146.0f); // header chrome is reserved

    // Same size again: the arrange cache must not hand back the stale layout after
    // the model changed (this is the sidebar-switch bug, kept as a regression test).
    ui.state->sidebarOpen = true;
    ui.Layout(1000.0f, 700.0f);
    CHECK_EQ(ui.sidebar->Bounds().w, 260.0f);
    CHECK_EQ(ui.sidebar->Bounds().h, 700.0f - 42.0f);
    CHECK_EQ(ui.tabs->Bounds().x, 260.0f);
}

TEST("root layout: find card floats above content and view modes still work") {
    RootFixture ui(kSampleDoc);
    ui.state->sidebarOpen = false;
    ui.state->mode = Mode::Source;
    ui.state->findOpen = false;
    ui.Layout(1200.0f, 800.0f);
    CHECK_EQ(ui.find->Bounds().h, 0.0f);
    CHECK_EQ(ui.preview->Bounds().w, 0.0f);      // source-only: preview retired
    CHECK_EQ(ui.source->Bounds().w, 1200.0f);
    CHECK_EQ(ui.status->Bounds().h, 42.0f);
    const float editorBottomBefore = ui.source->Bounds().Bottom();

    ui.state->mode = Mode::Split;
    ui.state->findOpen = true;
    ui.Layout(1200.0f, 800.0f);
    // Floating card: sits above the status bar and never shrinks the editors.
    CHECK_EQ(ui.find->Bounds().h, ui.find->CardHeight());
    CHECK(ui.source->Bounds().w > 0.0f);
    CHECK(ui.preview->Bounds().w > 0.0f);
    CHECK_NEAR(ui.source->Bounds().w + ui.preview->Bounds().w + 8.0f, 1200.0f, 1.0f);
    CHECK_NEAR(ui.source->Bounds().Bottom(), editorBottomBefore, 0.5f);
    CHECK_NEAR(ui.find->Bounds().Bottom(), ui.status->Bounds().y - 12.0f, 0.5f);
    // Centred horizontally inside the editor area (sidebar closed -> centre 600).
    CHECK_NEAR(ui.find->Bounds().x + ui.find->Bounds().w * 0.5f, 600.0f, 0.5f);

    // The card is on top of the editors: hit-testing inside it reaches the find
    // bar, not the source/preview widget underneath.
    const wui::Point inside{ui.find->Bounds().x + 60.0f, ui.find->Bounds().y + 20.0f};
    wui::Widget* hit = ui.root->HitTest(inside);
    CHECK(hit == ui.find.get());

    // Unfolding replace grows the card upward without moving the editors.
    ui.state->findTab = 1;
    ui.Layout(1200.0f, 800.0f);
    CHECK(ui.find->Bounds().h > 60.0f);
    CHECK_NEAR(ui.find->Bounds().Bottom(), ui.status->Bounds().y - 12.0f, 0.5f);
    CHECK_NEAR(ui.source->Bounds().Bottom(), editorBottomBefore, 0.5f);
}


TEST("tabs: select, close, new and the sidebar toggle") {
    InstallServices();
    auto state = MakeState("body");
    // Open sidebar: the strip reserves no room for its toggle, so the first tab
    // starts at 8 DIP. (Closed, the toggle takes the first 36 DIP.)
    state->sidebarOpen = true;
    auto bar = std::make_shared<TabBarWidget>(state);
    bar->SetTabs({{L"A", false}, {L"B", true}}, 0);
    bar->Arrange(wui::Rect{0.0f, 0.0f, 900.0f, 40.0f});

    int selected = -1;
    int closed = -1;
    int newTab = 0;
    int sidebarToggles = 0;
    bar->OnTabSelected = [&](size_t i) { selected = static_cast<int>(i); };
    bar->OnTabClosed = [&](size_t i) { closed = static_cast<int>(i); };
    bar->OnNewTab = [&]() { ++newTab; };
    bar->OnSidebarToggle = [&]() { ++sidebarToggles; };

    // Click the middle of the second tab (first is ~166 DIP wide with fake metrics).
    bar->OnPointerDown(wui::Point{260.0f, 20.0f});
    bar->OnPointerUp(wui::Point{260.0f, 20.0f});
    CHECK_EQ(selected, 1);

    // The close cross only exists in the rightmost 22 DIP of the tab.
    const float natural = 13.75f * 9.0f + 42.0f; // fake "中" cell * 9 + padding
    bar->OnPointerDown(wui::Point{8.0f + natural - 15.0f, 17.0f});
    CHECK_EQ(closed, 0);

    // New-tab button is parked after both tabs.
    const float plusX = 8.0f + 2.0f * (natural + 4.0f) + 12.0f;
    bar->OnPointerDown(wui::Point{plusX, 20.0f});
    CHECK_EQ(newTab, 1);

    // With the sidebar closed the leftmost 28 DIP of the strip is its toggle.
    state->sidebarOpen = false;
    bar->OnPointerDown(wui::Point{20.0f, 17.0f});
    CHECK_EQ(sidebarToggles, 1);
}

TEST("tabs: hovering a tab reports its index and anchor once") {
    InstallServices();
    auto state = MakeState("body");
    state->sidebarOpen = true;
    auto bar = std::make_shared<TabBarWidget>(state);
    bar->SetTabs({{L"A", false, L"C:\\docs\\a.md"},
                  {L"B", true, L"C:\\docs\\b.md"}}, 0);
    bar->Arrange(wui::Rect{0.0f, 0.0f, 900.0f, 40.0f});

    std::vector<int> hovered;
    std::vector<float> anchors;
    bar->OnTabHover = [&](int index, wui::Point anchor) {
        hovered.push_back(index);
        anchors.push_back(anchor.x);
        if (index >= 0) CHECK_NEAR(anchor.y, 40.0f, 0.01f);
    };

    bar->OnPointerMove(wui::Point{60.0f, 20.0f});   // first tab
    CHECK_EQ(hovered.size(), 1u);
    CHECK_EQ(hovered.back(), 0);
    const float firstAnchor = anchors.back();
    bar->OnPointerMove(wui::Point{80.0f, 22.0f});   // still the first tab
    CHECK_EQ(hovered.size(), 1u);

    bar->OnPointerMove(wui::Point{260.0f, 20.0f});  // second tab
    CHECK_EQ(hovered.size(), 2u);
    CHECK_EQ(hovered.back(), 1);
    CHECK(anchors.back() > firstAnchor);

    bar->OnPointerMove(wui::Point{880.0f, 20.0f});  // past the tabs
    CHECK_EQ(hovered.size(), 3u);
    CHECK_EQ(hovered.back(), -1);

    bar->OnPointerMove(wui::Point{260.0f, 20.0f});
    bar->OnPointerLeave();
    CHECK_EQ(hovered.size(), 5u);
    CHECK_EQ(hovered.back(), -1);
}

TEST("tabs: a long title is ellipsised to fit one line") {
    InstallServices();
    auto state = MakeState("body");
    state->sidebarOpen = true;
    auto bar = std::make_shared<TabBarWidget>(state);
    bar->SetTabs({{L"ARCHITECTURE_REVIEW.md", false}, {L"second.md", false}}, 0);
    bar->Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 40.0f});

    wui::RecordingPaintContext recorder;
    bar->PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    const std::string& ops = recorder.Text();

    // Two tabs, both ~166 DIP wide with the fake metrics, so the label box is
    // (166 - 34) = 132 DIP. DWrite wraps anything wider, which is what painted a
    // second line of "..." under the first; every recorded run has to fit.
    const float labelBox = 166.0f - 34.0f + 0.5f;
    size_t pos = 0;
    int runs = 0;
    bool sawEllipsis = false;
    while ((pos = ops.find("text \"", pos)) != std::string::npos) {
        pos += 6;
        const size_t end = ops.find('"', pos);
        if (end == std::string::npos) break;
        const std::string run = ops.substr(pos, end - pos);
        pos = end + 1;
        ++runs;
        const std::wstring wide = wui::Utf8ToWide(run);
        const wui::Size measured = g_fakeText.Measure(wide, 12.5f, wui::WeightSemiBold, L"Segoe UI");
        CHECK(measured.w <= labelBox);
        if (wide.find(L"…") != std::wstring::npos) sawEllipsis = true;
    }
    CHECK_EQ(runs, 2);
    CHECK(sawEllipsis); // the long one was truncated instead of allowed to wrap
}

TEST("about card: logo header, version line, website link and a single close button") {
    InstallServices();
    AboutLayer about(L"2.2.0");
    about.SetBounds(wui::Rect{0.0f, 0.0f, 1000.0f, 700.0f});
    CHECK(about.Active());

    wui::RecordingPaintContext recorder;
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    about.Paint(recorder, palette);
    const std::string& ops = recorder.Text();
    CHECK(Contains(ops, "text \"Jmark\""));
    CHECK(Contains(ops, "版本 2.2.0"));
    CHECK(Contains(ops, "text \"确定\""));
    CHECK(Contains(ops, "www.emsoro.cn"));
    // The description is part of the card, not a separate dialog.
    CHECK(Contains(ops, "Markdown"));
    // The update check starts in the checking state and offers no download link.
    CHECK(Contains(ops, "正在检查更新"));
    CHECK(!Contains(ops, "下载更新"));

    // Clicking the website line opens the link without dismissing the card.
    // Card is 460x400 centred in 1000x700: website row is y 412..430.
    int opened = 0;
    about.OnOpenWebsite = [&]() { ++opened; };
    CHECK(about.OnPointerDown(wui::Point{320.0f, 421.0f}));
    about.OnPointerUp(wui::Point{320.0f, 421.0f});
    CHECK_EQ(opened, 1);
    CHECK(about.Active());

    // Escape and Enter both close it; every other key is swallowed while it is up.
    CHECK(about.OnKeyDown(VK_ESCAPE, 0));
    CHECK(!about.Active());

    AboutLayer second(L"2.2.0");
    second.SetBounds(wui::Rect{0.0f, 0.0f, 1000.0f, 700.0f});
    CHECK(second.OnKeyDown(VK_RETURN, 0));
    CHECK(!second.Active());
}

TEST("about card: update row reflects up-to-date, failed and available results") {
    InstallServices();
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    const wui::Rect bounds{0.0f, 0.0f, 1000.0f, 700.0f};

    AboutLayer upToDate(L"2.3.8");
    upToDate.SetBounds(bounds);
    upToDate.SetUpdateState(AboutLayer::UpdateState::UpToDate);
    wui::RecordingPaintContext upRec;
    upToDate.Paint(upRec, palette);
    CHECK(Contains(upRec.Text(), "已是最新版本"));
    CHECK(!Contains(upRec.Text(), "下载更新"));

    AboutLayer failed(L"2.3.8");
    failed.SetBounds(bounds);
    failed.SetUpdateState(AboutLayer::UpdateState::Failed);
    wui::RecordingPaintContext failRec;
    failed.Paint(failRec, palette);
    CHECK(Contains(failRec.Text(), "检查更新失败"));
    CHECK(!Contains(failRec.Text(), "下载更新"));

    // Available: the status names the remote version and a download button shows
    // up. Clicking it opens the download URL without closing the card.
    AboutLayer available(L"2.3.8");
    available.SetBounds(bounds);
    const std::wstring url = L"https://www.emsoro.cn/assets/download/Jmark.exe";
    available.SetUpdateState(AboutLayer::UpdateState::Available, L"2.3.9", url);
    CHECK(available.GetUpdateState() == AboutLayer::UpdateState::Available);
    wui::RecordingPaintContext availRec;
    available.Paint(availRec, palette);
    CHECK(Contains(availRec.Text(), "发现新版本 2.3.9"));
    CHECK(Contains(availRec.Text(), "下载更新"));

    std::wstring downloaded;
    available.OnDownloadUpdate = [&](const std::wstring& link) { downloaded = link; };
    // Download button sits at x 612..704, y 436..462.
    CHECK(available.OnPointerDown(wui::Point{658.0f, 449.0f}));
    available.OnPointerUp(wui::Point{658.0f, 449.0f});
    CHECK(downloaded == url);
    CHECK(available.Active());

    // Closing still works on the 确定 button (x 618..706, y 494..526).
    CHECK(available.OnPointerDown(wui::Point{660.0f, 510.0f}));
    available.OnPointerUp(wui::Point{660.0f, 510.0f});
    CHECK(!available.Active());
}

TEST("update check: dotted versions compare numerically") {
    CHECK(jrim::update::CompareVersions("2.3.9", "2.3.8") > 0);
    CHECK(jrim::update::CompareVersions("2.3.8", "2.3.9") < 0);
    CHECK_EQ(jrim::update::CompareVersions("2.3.8", "2.3.8.0"), 0);
    CHECK(jrim::update::CompareVersions("1.2.16", "1.2.15") > 0);
    CHECK(jrim::update::CompareVersions("v1.3.0", "1.3") == 0);
    CHECK(jrim::update::CompareVersions("2.10", "2.9") > 0);
}

TEST("update check: apps.json catalog parses entries and rejects broken input") {
    const std::string json = R"({
      "schema": 1,
      "updated": "2026-12-18",
      "apps": [
        {"id": "notepadx", "name": "NotepadX", "version": "1.2.16", "download": "https://x/a.exe"},
        {"id": "jmark", "name": "Jmark", "version": "2.3.8", "page": "https://github.com/Emsoro/Jmark",
         "download": "https://www.emsoro.cn/assets/download/Jmark.exe"},
        {"id": "noversion", "name": "Broken"}
      ]
    })";
    std::vector<jrim::update::AppInfo> apps;
    CHECK(jrim::update::ParseAppCatalog(json, apps));
    CHECK_EQ(apps.size(), size_t{2});
    CHECK(apps[1].id == "jmark");
    CHECK(apps[1].version == "2.3.8");
    CHECK(apps[1].download == "https://www.emsoro.cn/assets/download/Jmark.exe");

    CHECK(!jrim::update::ParseAppCatalog("{\"apps\": [", apps));
    CHECK(!jrim::update::ParseAppCatalog("{\"other\": []}", apps));
    CHECK(jrim::update::SelfAppId() == std::string("jmark"));
}

TEST("preview: a wrapped paragraph selects the visual row it was clicked on") {
    InstallServices();
    // One long paragraph: at 14 px the fake metrics make it wrap into several rows,
    // so row 2 of the paint is a continuation, not a new source line.
    auto state = MakeState(
        "aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj "
        "kkkk llll mmmm nnnn oooo pppp qqqq rrrr ssss tttt\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    {
        wui::RecordingPaintContext recorder;
        preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    }

    // Text starts 10 DIP below the top; rows are painted on PreviewLinePitch.
    const float textTop = 10.0f;
    const float pitch = state->PreviewLinePitch();
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    // Click 6 DIP into the SECOND visual row of the paragraph.
    preview.OnPointerDown(wui::Point{60.0f, textTop + pitch + 6.0f});
    CHECK(state->buffer.LineOf(state->caret) == 0u);
    // The caret must land on the continuation text of that row, not at the start of
    // the paragraph (which is what per-source-line mapping produced).
    CHECK(state->caret > 20u);

    // And the highlight must be one band per visual row, never one tall block.
    state->selAnchor = 0;
    state->caret = state->buffer.Size();
    wui::RecordingPaintContext plain;
    wui::RecordingPaintContext selected;
    state->selAnchor = static_cast<size_t>(-1);
    preview.PaintTree(plain, MakeThemePalette(kDefaultTheme));
    state->selAnchor = 0;
    preview.PaintTree(selected, MakeThemePalette(kDefaultTheme));

    // The recorder writes fills as "fill x y w h rgba(...)", one per line.
    CHECK_EQ(state->selAnchor, (size_t)0);
    CHECK(state->caret > 0u);
    CHECK(plain.OpCount() > 0);
    CHECK_NEAR(state->previewScroll, 0.0f, 1.0f);
    int added = 0;
    float tallest = 0.0f;
    AddedFills(plain.Text(), selected.Text(), &added, &tallest);
    CHECK(added >= 2);                    // one band per wrapped visual row, never one block
    CHECK(tallest <= pitch + 1.0f);       // and none of them spans several rows
    CHECK(tallest >= pitch - 10.0f);      // a real band, not a 1 px sliver from a flat drag
}

TEST("preview: a short horizontal drag paints a full-height band") {
    InstallServices();
    auto state = MakeState("alpha beta gamma\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // Drag sideways inside the first text row: the pointer's y barely moves, so a
    // highlight derived from the pointer's y range collapses into a 1 px sliver.
    const float rowY = 10.0f + 6.0f;
    preview.OnPointerDown(wui::Point{60.0f, rowY});
    preview.OnPointerMove(wui::Point{100.0f, rowY});
    CHECK(state->selAnchor != static_cast<size_t>(-1));
    CHECK(state->caret > state->selAnchor);

    wui::RecordingPaintContext plain;
    wui::RecordingPaintContext selected;
    const size_t anchor = state->selAnchor;
    const size_t caret = state->caret;
    state->selAnchor = static_cast<size_t>(-1);
    preview.PaintTree(plain, MakeThemePalette(kDefaultTheme));
    state->selAnchor = anchor;
    state->caret = caret;
    preview.PaintTree(selected, MakeThemePalette(kDefaultTheme));

    int added = 0;
    float tallest = 0.0f;
    AddedFills(plain.Text(), selected.Text(), &added, &tallest);
    const float pitch = state->PreviewLinePitch();
    CHECK(added >= 1);
    CHECK(tallest >= pitch - 10.0f); // the band is a text row tall, not a sliver
    CHECK(tallest <= pitch + 1.0f);  // and never taller than one row
}

TEST("preview: a backwards selection paints the same bands as a forwards one") {
    InstallServices();
    std::string line;
    for (int i = 0; i < 30; ++i) line += "测试 ";
    auto state = MakeState(line + "\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // Same range, dragged right-to-left (anchor after the caret). Ordering the two
    // ends wrongly made every band compare empty, so nothing was highlighted.
    const auto bands = [&](size_t anchor, size_t caret) {
        state->selAnchor = anchor;
        state->caret = caret;
        wui::RecordingPaintContext selected;
        preview.PaintTree(selected, MakeThemePalette(kDefaultTheme));
        wui::RecordingPaintContext plain;
        const size_t keepAnchor = state->selAnchor;
        const size_t keepCaret = state->caret;
        state->selAnchor = static_cast<size_t>(-1);
        preview.PaintTree(plain, MakeThemePalette(kDefaultTheme));
        state->selAnchor = keepAnchor;
        state->caret = keepCaret;
        int added = 0;
        float tallest = 0.0f;
        AddedFills(plain.Text(), selected.Text(), &added, &tallest);
        return std::pair<int, float>(added, tallest);
    };

    const auto forward = bands(0, state->buffer.Size() / 2);
    const auto backward = bands(state->buffer.Size() / 2, 0);
    CHECK(forward.first >= 2);
    CHECK_EQ(backward.first, forward.first);
    CHECK_NEAR(backward.second, forward.second, 0.5f);
}

TEST("preview: the caret inside a word tracks the pointer, not the fallback metrics") {
    InstallServices();
    wui::TextSystem::Set(&g_nonAdditiveText);
    auto state = MakeState("一二三四五\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // The word is five glyphs wide and starts at textLeft (50). Clicking halfway
    // into it must land mid-word: measuring prefixes made the caret run ahead of the
    // pointer, so a short drag selected twice the characters it moved over.
    state->selAnchor = static_cast<size_t>(-1);
    state->caret = 0;
    preview.OnPointerDown(wui::Point{50.0f + 77.0f * 0.5f, 10.0f + 6.0f});
    CHECK_EQ(state->caret, (size_t)6); // two characters in, not one

    InstallServices(); // back to the linear fake for the following tests
}

TEST("preview: the highlight edge lands on the caret, not a measured prefix away") {
    InstallServices();
    wui::TextSystem::Set(&g_nonAdditiveText);
    auto state = MakeState("一二三四五\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    state->selAnchor = 0;
    state->caret = 6; // two characters in: mid-word, so the edge is partial
    wui::RecordingPaintContext selected;
    preview.PaintTree(selected, MakeThemePalette(kDefaultTheme));
    wui::RecordingPaintContext plain;
    state->selAnchor = static_cast<size_t>(-1);
    const size_t keepCaret = state->caret;
    preview.PaintTree(plain, MakeThemePalette(kDefaultTheme));
    state->selAnchor = 0;
    state->caret = keepCaret;

    const auto before = FillOps(plain.Text());
    const auto after = FillOps(selected.Text());
    float caretX = -1.0f;
    float bandX0 = -1.0f, bandX1 = -1.0f;
    // The caret is painted in both states, so it is read from the full recording.
    for (const auto& op : after) {
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(op.c_str() + 5, "%f %f %f %f", &x, &y, &w, &h) != 4) continue;
        if (w > 1.0f && w < 2.0f && h >= 18.0f && h <= 22.0f) caretX = x;
    }
    for (const auto& op : after) {
        if (std::find(before.begin(), before.end(), op) != before.end()) continue;
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(op.c_str() + 5, "%f %f %f %f", &x, &y, &w, &h) != 4) continue;
        if (h >= 20.0f && w > 3.0f) { bandX0 = x; bandX1 = x + w; }
    }
    CHECK(caretX > 0.0f);
    CHECK(bandX0 > 0.0f);
    CHECK_NEAR(bandX0, 50.0f, 1.0f);  // selection starts at the column edge
    CHECK_NEAR(bandX1, caretX, 1.0f); // and ends exactly on the caret
    // Two individual CJK glyphs, each measured on its own (non-additive service).
    const float twoGlyphs = 2.0f * wui::TextSystem::Get()
                                      ->Measure(L"一", 16.0f, wui::WeightNormal, L"").w;
    CHECK_NEAR(bandX1 - bandX0, twoGlyphs, 1.5f);

    InstallServices(); // back to the linear fake for the following tests
}

TEST("preview: a fully selected wrapped paragraph highlights every painted row") {
    InstallServices();
    // One source line of many short words: it wraps into several rows, and the
    // highlight has to cover all of them. Predicting the wrap with a wider column
    // than the painter used left the last rows unhighlighted.
    std::string line;
    for (int i = 0; i < 60; ++i) line += "测试 ";
    auto state = MakeState(line + "\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    state->selAnchor = 0;
    state->caret = state->buffer.Size();
    wui::RecordingPaintContext plain;
    wui::RecordingPaintContext selected;
    state->selAnchor = static_cast<size_t>(-1);
    preview.PaintTree(plain, MakeThemePalette(kDefaultTheme));
    state->selAnchor = 0;
    preview.PaintTree(selected, MakeThemePalette(kDefaultTheme));

    // Text ops record their rect: `text "…" x y w h size=…`. Distinct rows with a
    // non-empty string are the visual lines this paragraph was painted on (the
    // empty ghost line after it paints an empty string).
    const auto distinctY = [&](const std::string& ops) {
        std::vector<int> ys;
        size_t pos = 0;
        while (pos < ops.size()) {
            const size_t end = ops.find('\n', pos);
            const std::string line = ops.substr(
                pos, end == std::string::npos ? std::string::npos : end - pos);
            if (line.rfind("text \"", 0) == 0) {
                const size_t close = line.find_last_of('"');
                const size_t open = line.find('"');
                float x = 0, y = 0, w = 0, h = 0;
                if (close > open + 1 && close != std::string::npos &&
                    std::sscanf(line.c_str() + close + 1, "%f %f %f %f",
                                &x, &y, &w, &h) == 4) {
                    const int key = static_cast<int>(y);
                    if (std::find(ys.begin(), ys.end(), key) == ys.end()) ys.push_back(key);
                }
            }
            if (end == std::string::npos) break;
            pos = end + 1;
        }
        return static_cast<int>(ys.size());
    };

    const int rows = distinctY(selected.Text());
    CHECK(rows >= 3); // otherwise the fixture does not exercise wrapping

    const auto before = FillOps(plain.Text());
    const auto after = FillOps(selected.Text());
    std::vector<int> bandRows;
    float shortest = 1000.0f, tallest = 0.0f;
    for (const auto& op : after) {
        if (std::find(before.begin(), before.end(), op) != before.end()) continue;
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(op.c_str() + 5, "%f %f %f %f", &x, &y, &w, &h) != 4) continue;
        const int key = static_cast<int>(y);
        if (std::find(bandRows.begin(), bandRows.end(), key) == bandRows.end()) {
            bandRows.push_back(key);
        }
        shortest = std::min(shortest, h);
        tallest = std::max(tallest, h);
        CHECK(x >= 40.0f);          // bands start inside the text column
        CHECK(x + w <= 420.0f);     // and never run past the widget
    }
    CHECK_EQ(static_cast<int>(bandRows.size()), rows); // every visual row, no extras
    CHECK(shortest >= state->PreviewLinePitch() - 2.0f); // a whole text row tall, never a sliver
    CHECK(tallest <= state->PreviewLinePitch() + 2.0f);
}

TEST("preview: the caret follows the visual row it was placed on") {
    InstallServices();
    std::string line;
    for (int i = 0; i < 60; ++i) line += "测试 ";
    auto state = MakeState(line + "\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    preview.SetFocused(true);
    state->selAnchor = static_cast<size_t>(-1);
    state->caret = 0;
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // Click 6 DIP into the SECOND visual row of the paragraph.
    const float pitch = state->PreviewLinePitch();
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + pitch + 6.0f});
    CHECK(state->buffer.LineOf(state->caret) == 0u);
    CHECK(state->caret > 0u);

    wui::RecordingPaintContext painted;
    preview.PaintTree(painted, MakeThemePalette(kDefaultTheme));

    // The caret is the only 1.5 DIP wide fill.
    float cx = 0.0f, cy = 0.0f, ch = 0.0f;
    bool found = false;
    const std::string& ops = painted.Text();
    size_t pos = 0;
    while (pos < ops.size()) {
        const size_t end = ops.find('\n', pos);
        const std::string op =
            ops.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (op.rfind("fill ", 0) == 0) {
            float x = 0, y = 0, w = 0, h = 0;
            if (std::sscanf(op.c_str() + 5, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
                std::fabs(w - 1.5f) < 0.01f) {
                cx = x;
                cy = y;
                ch = h;
                found = true;
            }
        }
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    CHECK(found);
    CHECK_NEAR(cy, 10.0f + pitch + 1.0f, 2.0f); // second visual row, not the first
    CHECK(ch >= state->kLineHeight - 4.0f && ch <= state->kLineHeight + 4.0f);
    CHECK(cx >= 45.0f);  // column of the click, not pushed right by the previous row
    CHECK(cx <= 70.0f);
}

TEST("preview: a click in a row's bottom padding still selects that row") {
    InstallServices();
    std::string line;
    for (int i = 0; i < 60; ++i) line += "测试 ";
    auto state = MakeState(line + "\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    state->selAnchor = static_cast<size_t>(-1);
    state->caret = 0;
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // The paragraph is 10 visual rows plus 6 DIP of bottom padding. A click in that
    // padding used to fall past the last painted row and jump to the paragraph end,
    // which read as "the last line cannot be clicked".
    wui::RecordingPaintContext plain;
    preview.PaintTree(plain, MakeThemePalette(kDefaultTheme));
    // Click in the bottom padding of the actual last visual row (whose height
    // depends on the wrap rule), not at a hard-coded row index.
    const float lastRowBottom = 10.0f + state->rows.Get(0);
    preview.OnPointerDown(wui::Point{60.0f, lastRowBottom - 3.0f});
    CHECK(state->caret > 0u);
    CHECK(state->caret < state->buffer.Size() - 1u); // inside the last row, not the end
    CHECK(state->caret > state->buffer.Size() / 2);  // and in the last visual row
}

TEST("preview: every source line of a soft-wrapped document is selectable") {
    InstallServices();
    // 14 source lines with no blank line between them: one paragraph block per
    // line. Word offsets used to be relative to the block, so from the second line
    // on every click mapped back into the first line and nothing could be selected.
    std::string doc;
    for (int i = 0; i < 14; ++i) doc += "一二三四五67890一二三四五67890\n";
    auto state = MakeState(doc);
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 900.0f, 700.0f});
    preview.ForceLayout(wui::Size{900.0f, 700.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // Soft-break lines in one paragraph share a 22 DIP pitch; locate line 5
    // through the row prefix instead of hard-coding a 28 DIP row height.
    const size_t line5 = state->buffer.LineStart(5);
    const size_t line6 = state->buffer.LineStart(6);
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    preview.OnPointerDown(wui::Point{120.0f, 10.0f + state->rows.Prefix(5) + 6.0f});
    CHECK(state->caret >= line5);
    CHECK(state->caret < line6);

    // Dragging down over lines 3..5 must paint a band on every one of them.
    state->selAnchor = state->buffer.LineStart(2);
    state->caret = state->buffer.LineStart(5);
    wui::RecordingPaintContext plain;
    wui::RecordingPaintContext selected;
    const size_t anchor = state->selAnchor;
    const size_t caret = state->caret;
    state->selAnchor = static_cast<size_t>(-1);
    preview.PaintTree(plain, MakeThemePalette(kDefaultTheme));
    state->selAnchor = anchor;
    state->caret = caret;
    preview.PaintTree(selected, MakeThemePalette(kDefaultTheme));

    const auto before = FillOps(plain.Text());
    const auto after = FillOps(selected.Text());
    std::vector<int> bandRows;
    for (const auto& op : after) {
        if (std::find(before.begin(), before.end(), op) != before.end()) continue;
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(op.c_str() + 5, "%f %f %f %f", &x, &y, &w, &h) != 4) continue;
        const int key = static_cast<int>(y);
        if (std::find(bandRows.begin(), bandRows.end(), key) == bandRows.end()) {
            bandRows.push_back(key);
        }
    }
    CHECK_EQ(static_cast<int>(bandRows.size()), 3); // lines 3, 4 and 5
}

TEST("preview: clicking a fenced code block places the caret on that source line") {
    InstallServices();
    auto state = MakeState("```cpp\nint alpha = 1;\nint beta = 2;\n```\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // Content lines are painted at y+16+i*18, starting 10 DIP below the top.
    // Click into the second code line, well below the (hidden) fence line.
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + 16.0f + 18.0f + 6.0f});
    CHECK_EQ(state->buffer.LineOf(state->caret), (size_t)2);

    // Typing must go into the code line, not into the ```cpp fence.
    CHECK(preview.OnChar(L'x'));
    CHECK(state->buffer.Line(0) == "```cpp");
    CHECK(state->buffer.Line(2).find('x') != std::string::npos);
}

TEST("preview: clicking a mermaid block places the caret on that source line") {
    InstallServices();
    auto state = MakeState("```mermaid\ngraph TD\n  A --> B\n```\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // The diagram covers the whole block; its second source line gets the lower
    // band. Use the height the paint measured, not a guessed diagram size.
    const float blockH = state->rows.Get(0);
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + blockH * 0.8f});
    CHECK_EQ(state->buffer.LineOf(state->caret), (size_t)2);
    CHECK(preview.OnChar(L'x'));
    CHECK(state->buffer.Line(0) == "```mermaid");
    CHECK(state->buffer.Line(2).find('x') != std::string::npos);
}

TEST("preview: clicking a math block places the caret on that source line") {
    InstallServices();
    auto state = MakeState("$$\nx = 1\ny = 2\n$$\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // Two formula source lines share the painted formula area; the lower band is
    // the second one. Derive the click from the measured height, not a constant.
    const float blockH = state->rows.Get(0);
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + blockH * 0.75f});
    CHECK_EQ(state->buffer.LineOf(state->caret), (size_t)2);
    CHECK(preview.OnChar(L'x'));
    CHECK(state->buffer.Line(0) == "$$");
    CHECK(state->buffer.Line(2).find('x') != std::string::npos);
}

TEST("preview: a single-line math block stays editable between its $$ markers") {
    InstallServices();
    auto state = MakeState("$$S = \\pi r^2$$\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }

    // Click well to the right: the caret must stop before the closing "$$", not
    // land after the marker where typing would silently end the formula.
    preview.OnPointerDown(wui::Point{300.0f, 10.0f + 20.0f});
    CHECK_EQ(state->caret, (size_t)13); // before the closing "$$" at byte 13
    CHECK(preview.OnChar(L'x'));
    CHECK(state->buffer.Line(0) == "$$S = \\pi r^2x$$");
}

TEST("split preview: typing edits the document when the preview has focus") {
    InstallServices();
    auto state = MakeState("```cpp\nint main() { return 0; }\n```\n");
    state->mode = Mode::Split;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + 16.0f + 6.0f});
    CHECK_EQ(state->buffer.LineOf(state->caret), (size_t)1);
    CHECK(preview.OnChar(L'x'));
    CHECK(state->buffer.Line(1).find('x') != std::string::npos);
}

TEST("preview render: inline formulas are typeset as bitmaps") {
    InstallServices();
    auto state = MakeState("行内公式 $\\frac{a}{b}$ 与 $x^2$ 在同一行。\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 300.0f});
    preview.ForceLayout(wui::Size{640.0f, 300.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    const std::string& ops = recorder.Text();
    // Each $...$ is one bitmap blitted between the surrounding text runs, and
    // the LaTeX source never shows up as literal text.
    size_t bitmaps = 0;
    for (size_t pos = 0; (pos = ops.find("bitmap ", pos)) != std::string::npos; pos += 7) {
        ++bitmaps;
    }
    CHECK_EQ(bitmaps, (size_t)2);
    CHECK(Contains(ops, "行内公式"));
    CHECK(!Contains(ops, "\\frac"));
    CHECK(!Contains(ops, "x^2"));
}

TEST("preview: clicking a formula shows source above, clicking away collapses it") {
    InstallServices();
    auto state = MakeState("$$\nALPHA + BETA\n$$\n\n普通段落\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);

    const auto occurrences = [](const std::string& text, const std::string& needle) {
        size_t n = 0, pos = 0;
        while ((pos = text.find(needle, pos)) != std::string::npos) {
            ++n;
            pos += needle.size();
        }
        return n;
    };
    wui::RecordingPaintContext plain;
    preview.PaintTree(plain, palette);
    // Collapsed, the formula is a typeset bitmap: its source text is nowhere on
    // screen, while the bitmap itself is.
    CHECK(Contains(plain.Text(), "bitmap "));
    CHECK_EQ(occurrences(plain.Text(), "ALPHA + BETA"), (size_t)0);

    // Open the source editor: the first click lands on a band of the formula.
    const float collapsedH = state->rows.Get(0);
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + collapsedH * 0.3f});
    CHECK_EQ(state->activeVerbatim, (size_t)0);
    CHECK_EQ(state->buffer.LineOf(state->caret), (size_t)1);

    wui::RecordingPaintContext editing;
    preview.PaintTree(editing, palette);
    // Editing shows the source line once above the still-typeset preview.
    CHECK_EQ(occurrences(editing.Text(), "ALPHA + BETA"), (size_t)1);
    CHECK(Contains(editing.Text(), "bitmap "));
    CHECK(preview.OnChar(L'x'));
    CHECK(state->buffer.Line(1).find('x') != std::string::npos);
    state->ParseBudget(10000, 500.0); // the host does this every frame

    // Repaint so hit-testing uses the expanded rows, then click the paragraph.
    wui::RecordingPaintContext beforeCollapse;
    preview.PaintTree(beforeCollapse, palette);
    const float expandedH = state->rows.Get(0);
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + expandedH + 28.0f});
    CHECK_EQ(state->activeVerbatim, static_cast<size_t>(-1));
    wui::RecordingPaintContext collapsed;
    preview.PaintTree(collapsed, palette);
    // Source editor gone: the line is no longer painted as text, only the
    // paragraph remains, and the formula is back to its bitmap.
    CHECK_EQ(occurrences(collapsed.Text(), state->buffer.Line(1)), (size_t)0);
    CHECK(Contains(collapsed.Text(), "bitmap "));
}

TEST("preview: editing a long formula wraps its source into full visual lines") {
    InstallServices();
    const std::string formula =
        "\\sum_{i=1}^{n} i^2 = \\frac{n(n+1)(2n+1)}{6}, \\qquad "
        "\\int_{0}^{\\infty} e^{-x^2}\\,dx = \\frac{\\sqrt{\\pi}}{2}";
    auto state = MakeState("$$\n" + formula + "\n$$\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);

    wui::RecordingPaintContext warm;
    preview.PaintTree(warm, palette);
    const float collapsedH = state->rows.Get(0);
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + collapsedH * 0.3f});
    CHECK_EQ(state->activeVerbatim, static_cast<size_t>(0));

    wui::RecordingPaintContext editing;
    preview.PaintTree(editing, palette);

    // The source is drawn as two soft-wrapped text ops (same glyphs, split at
    // a wrap point) rather than one wide line that DWrite folds and clips.
    const auto textOps = [](const std::string& text) {
        std::vector<std::string> out;
        std::istringstream iss(text);
        std::string line;
        while (std::getline(iss, line)) {
            if (line.rfind("text ", 0) == 0) out.push_back(line);
        }
        return out;
    };
    const auto ops = textOps(editing.Text());
    int sourceLines = 0;
    for (const auto& op : ops) {
        if (op.find("sum_{i=1}") != std::string::npos ||
            op.find("sqrt{\\pi}") != std::string::npos ||
            op.find("dx =") != std::string::npos ||
            op.find("n(n+1)") != std::string::npos) {
            ++sourceLines;
        }
    }
    CHECK(sourceLines >= 2);
    // The expanded block is taller than the collapsed one by at least two
    // 18 DIP source lines plus padding, so the second line is not clipped.
    CHECK(state->rows.Get(0) > collapsedH + 36.0f);
}

TEST("preview: a long code line wraps inside its box") {
    InstallServices();
    const std::string json =
        "{\"title\":{\"text\":\"每月写作字数\"},\"tooltip\":{},\"xAxis\":{\"type\":\"category\","
        "\"data\":[\"1月\",\"2月\",\"3月\",\"4月\",\"5月\",\"6月\"]},\"yAxis\":{\"type\":\"value\"},"
        "\"series\":[{\"type\":\"bar\",\"data\":[820,932,1290,1330,1520,1780],"
        "\"itemStyle\":{\"color\":\"#4f6ef7\"}}]}";
    auto state = MakeState("```echarts\n" + json + "\n```\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 700.0f});
    preview.ForceLayout(wui::Size{420.0f, 700.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext rec;
    preview.PaintTree(rec, palette);

    // The code box is the widest fillrr; its height must grow past a single
    // 18 DIP line to hold the wrapped JSON.
    float boxW = 0.0f, boxH = 0.0f;
    std::vector<float> textYs;
    std::istringstream lines(rec.Text());
    std::string line;
    while (std::getline(lines, line)) {
        if (line.rfind("fillrr ", 0) == 0) {
            float x = 0, y = 0, w = 0, h = 0;
            if (std::sscanf(line.c_str() + 7, "%f %f %f %f", &x, &y, &w, &h) == 4 && w > boxW) {
                boxW = w;
                boxH = h;
            }
        } else if (line.rfind("text ", 0) == 0) {
            const size_t q = line.find('"', 5);
            const size_t qe = line.rfind('"');
            if (q != std::string::npos && qe != std::string::npos && qe > q) {
                float x = 0, y = 0, w = 0, h = 0;
                // After the closing quote come the rect coordinates.
                if (std::sscanf(line.c_str() + qe + 1, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
                    y >= 10.0f && y < 10.0f + boxH + 20.0f) {
                    if (std::find(textYs.begin(), textYs.end(), y) == textYs.end()) {
                        textYs.push_back(y);
                    }
                }
            }
        }
    }
    CHECK(boxW > 100.0f);
    CHECK(boxH >= 70.0f); // several wrapped rows, not one 18 DIP line
    CHECK(textYs.size() >= 4);

    // Clicking on the second wrapped row lands later in the same source line.
    const size_t line1 = 1;
    const size_t startOfLine = state->buffer.LineStart(line1);
    preview.OnPointerDown(wui::Point{70.0f, 10.0f + 16.0f + 9.0f});
    const size_t first = state->caret;
    preview.OnPointerDown(wui::Point{70.0f, 10.0f + 16.0f + 18.0f + 9.0f});
    const size_t second = state->caret;
    CHECK(first >= startOfLine && first < startOfLine + json.size());
    CHECK(second > first);
}

TEST("preview: dragging across a formula's source paints a selection band") {
    InstallServices();
    auto state = MakeState("$$S = \\pi r^2$$\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, palette);
    }
    // Open the source editor with the first click.
    preview.OnPointerDown(wui::Point{300.0f, 10.0f + 20.0f});
    CHECK_EQ(state->activeVerbatim, (size_t)0);
    wui::RecordingPaintContext editing;
    preview.PaintTree(editing, palette);

    // Drag across the expanded source line (top = 10 + 8, pitch = 18).
    const float srcY = 10.0f + 8.0f + 9.0f;
    preview.OnPointerDown(wui::Point{70.0f, srcY});
    preview.OnPointerMove(wui::Point{150.0f, srcY});
    CHECK(state->selAnchor != static_cast<size_t>(-1));
    CHECK(state->caret > state->selAnchor);
    // The selection stays inside the formula, never across the "$$" markers.
    CHECK(state->selAnchor >= 2);
    CHECK(state->caret <= 13);

    wui::RecordingPaintContext plain;
    wui::RecordingPaintContext selected;
    const size_t anchor = state->selAnchor;
    const size_t caret = state->caret;
    state->selAnchor = static_cast<size_t>(-1);
    preview.PaintTree(plain, palette);
    state->selAnchor = anchor;
    state->caret = caret;
    preview.PaintTree(selected, palette);

    int added = 0;
    float tallest = 0.0f;
    AddedFills(plain.Text(), selected.Text(), &added, &tallest);
    CHECK(added >= 1);
    CHECK(tallest >= 15.0f); // a text row tall, not a sliver
    CHECK(tallest <= 23.0f); // and never taller than one row
}

TEST("preview: clicking a mermaid diagram shows its source above the chart") {
    InstallServices();
    auto state = MakeState("```mermaid\ngraph TD\n  A --> B\n```\n\n普通段落\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);

    wui::RecordingPaintContext plain;
    preview.PaintTree(plain, palette);
    CHECK(!Contains(plain.Text(), "graph TD"));

    preview.OnPointerDown(wui::Point{60.0f, 10.0f + state->rows.Get(0) * 0.5f});
    CHECK_EQ(state->activeVerbatim, (size_t)0);
    wui::RecordingPaintContext editing;
    preview.PaintTree(editing, palette);
    CHECK(Contains(editing.Text(), "graph TD"));
    CHECK(Contains(editing.Text(), "A --> B"));

    // A click on another block collapses the source away.
    const float expandedH = state->rows.Get(0);
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + expandedH + 28.0f});
    CHECK_EQ(state->activeVerbatim, static_cast<size_t>(-1));
    wui::RecordingPaintContext collapsed;
    preview.PaintTree(collapsed, palette);
    CHECK(!Contains(collapsed.Text(), "graph TD"));
}

TEST("mermaid: sequence diagram parses participants, messages and paints them") {
    const std::string src =
        "sequenceDiagram\n"
        "    participant 我 as 写作者\n"
        "    participant 文档 as Markdown\n"
        "    我->>文档: 记下想法\n"
        "    文档-->>我: 呈现结构\n"
        "    我->>文档: 补上图表与说明\n"
        "    文档-->>我: 准备分享\n";
    MermaidGraph graph = ParseMermaid(src);
    CHECK(graph.valid);
    CHECK(graph.kind == MermaidKind::Sequence);
    CHECK_EQ(graph.actors.size(), (size_t)2);
    CHECK(graph.actors[0].id == L"我");
    CHECK(graph.actors[0].label == L"写作者");
    CHECK(graph.actors[1].label == L"Markdown");
    CHECK_EQ(graph.messages.size(), (size_t)4);
    CHECK_EQ(graph.messages[0].from, (size_t)0);
    CHECK_EQ(graph.messages[0].to, (size_t)1);
    CHECK(!graph.messages[0].dashed);
    CHECK(graph.messages[0].arrow);
    CHECK(graph.messages[0].label == L"记下想法");
    CHECK_EQ(graph.messages[1].from, (size_t)1);
    CHECK_EQ(graph.messages[1].to, (size_t)0);
    CHECK(graph.messages[1].dashed);
    CHECK(graph.messages[1].label == L"呈现结构");

    LayoutMermaid(graph, 600.0f, nullptr);
    CHECK(graph.width > 0.0f);
    CHECK(graph.height > 0.0f);
    CHECK(graph.actors[1].x > graph.actors[0].x);
    CHECK(graph.messages[3].y > graph.messages[0].y);

    wui::RecordingPaintContext recorder;
    const float painted = PaintMermaid(
        recorder, graph, wui::Rect{0.0f, 0.0f, graph.width, graph.height},
        DiagramDesignLightStyle());
    CHECK(painted > 0.0f);
    const std::string& ops = recorder.Text();
    CHECK(Contains(ops, "text \"写作者\""));
    CHECK(Contains(ops, "text \"Markdown\""));
    CHECK(Contains(ops, "text \"记下想法\""));
    CHECK(Contains(ops, "text \"呈现结构\""));
    CHECK(Contains(ops, "text \"补上图表与说明\""));
    CHECK(Contains(ops, "text \"准备分享\""));
    // Source keywords never leak into the painted labels.
    CHECK(!Contains(ops, "participant"));
    CHECK(!Contains(ops, "->>"));
    // Lifelines, messages and arrowheads all draw lines.
    CHECK(Contains(ops, "line ("));
    CHECK(Contains(ops, "fillrr "));
}

TEST("mermaid: mindmap parses the indentation tree and paints every node") {
    const std::string src =
        "mindmap\n"
        "  root((一份好文档))\n"
        "    读起来舒服\n"
        "      清楚的标题\n"
        "      合适的留白\n"
        "    写起来顺手\n"
        "      直接编辑\n"
        "      随时看源码\n"
        "    分享时完整\n"
        "      图文相伴\n"
        "      多种导出\n";
    MermaidGraph graph = ParseMermaid(src);
    CHECK(graph.valid);
    CHECK(graph.kind == MermaidKind::Mindmap);
    CHECK_EQ(graph.mindNodes.size(), (size_t)10);
    const auto& nodes = graph.mindNodes;
    CHECK(nodes[0].label == L"一份好文档");
    CHECK_EQ(nodes[0].parent, static_cast<size_t>(-1));
    CHECK(nodes[0].depth == 0);
    CHECK(nodes[0].circle);
    CHECK(nodes[1].label == L"读起来舒服");
    CHECK_EQ(nodes[1].parent, (size_t)0);
    CHECK(nodes[1].depth == 1);
    CHECK(nodes[2].label == L"清楚的标题");
    CHECK_EQ(nodes[2].parent, (size_t)1);
    CHECK(nodes[2].depth == 2);
    CHECK(nodes[3].label == L"合适的留白");
    CHECK_EQ(nodes[3].parent, (size_t)1);
    CHECK(nodes[4].label == L"写起来顺手");
    CHECK_EQ(nodes[4].parent, (size_t)0);
    CHECK(nodes[4].depth == 1);
    CHECK(nodes[9].label == L"多种导出");
    CHECK_EQ(nodes[9].parent, (size_t)7);
    CHECK(nodes[9].depth == 2);
    CHECK(nodes[8].label == L"图文相伴");
    CHECK_EQ(nodes[8].parent, (size_t)7);

    LayoutMermaid(graph, 600.0f, nullptr);
    CHECK(graph.width > 0.0f);
    CHECK(graph.height > 0.0f);
    // Depth grows left-to-right, siblings stack top-to-bottom and a parent is
    // vertically centred over its children.
    CHECK(nodes[0].x < nodes[1].x);
    CHECK(nodes[1].x < nodes[2].x);
    CHECK(nodes[2].y < nodes[3].y);
    CHECK(nodes[2].y < nodes[1].y);
    CHECK(nodes[1].y < nodes[3].y);
    CHECK(nodes[3].y < nodes[4].y);
    CHECK(nodes[4].y < nodes[7].y);

    wui::RecordingPaintContext recorder;
    const float painted = PaintMermaid(
        recorder, graph, wui::Rect{0.0f, 0.0f, graph.width, graph.height},
        DiagramDesignLightStyle());
    CHECK(painted > 0.0f);
    const std::string& ops = recorder.Text();
    CHECK(Contains(ops, "text \"一份好文档\""));
    CHECK(Contains(ops, "text \"读起来舒服\""));
    CHECK(Contains(ops, "text \"清楚的标题\""));
    CHECK(Contains(ops, "text \"写起来顺手\""));
    CHECK(Contains(ops, "text \"直接编辑\""));
    CHECK(Contains(ops, "text \"多种导出\""));
    // Shape syntax is stripped from the labels, and the root keyword too.
    CHECK(!Contains(ops, "root"));
    CHECK(!Contains(ops, "(("));
    // Connectors between parent and child are cubic curves drawn as lines.
    CHECK(Contains(ops, "line ("));
}

TEST("mermaid: gantt parses sections, dates and after dependencies") {
    const std::string src =
        "gantt\n"
        "    title 从想法到作品\n"
        "    dateFormat YYYY-MM-DD\n"
        "    section 准备\n"
        "    记录与整理 :a, 2026-10-26, 2d\n"
        "    section 创作\n"
        "    写作与配图 :b, after a, 2d\n"
        "    section 分享\n"
        "    检查与导出 :c, after b, 1d\n";
    MermaidGraph graph = ParseMermaid(src);
    CHECK(graph.valid);
    CHECK(graph.kind == MermaidKind::Gantt);
    CHECK(graph.title == L"从想法到作品");
    CHECK_EQ(graph.ganttTasks.size(), (size_t)3);
    const auto& tasks = graph.ganttTasks;
    CHECK(tasks[0].name == L"记录与整理");
    CHECK(tasks[0].section == L"准备");
    CHECK(tasks[0].id == L"a");
    CHECK(tasks[0].hasDate);
    CHECK(tasks[0].durationDays == 2);
    CHECK(tasks[0].startDay == 0);
    CHECK(tasks[1].name == L"写作与配图");
    CHECK(tasks[1].section == L"创作");
    CHECK(tasks[1].id == L"b");
    CHECK(tasks[1].afterId == L"a");
    CHECK(tasks[1].durationDays == 2);
    CHECK(tasks[1].startDay == 2);
    CHECK(tasks[2].name == L"检查与导出");
    CHECK(tasks[2].section == L"分享");
    CHECK(tasks[2].id == L"c");
    CHECK(tasks[2].afterId == L"b");
    CHECK(tasks[2].durationDays == 1);
    CHECK(tasks[2].startDay == 4);
    CHECK(graph.ganttDays == 5);

    LayoutMermaid(graph, 600.0f, nullptr);
    CHECK(graph.width > 0.0f);
    CHECK(graph.height > 0.0f);
    CHECK(graph.ganttLabelW > 0.0f);
    CHECK(graph.ganttDayW > 0.0f);
    CHECK_EQ(graph.ganttRows.size(), (size_t)6);
    CHECK(graph.ganttRows[0].section);
    CHECK(graph.ganttRows[0].label == L"准备");
    CHECK_EQ(graph.ganttRows[1].task, (size_t)0);
    CHECK(graph.ganttRows[2].section);
    CHECK(graph.ganttRows[2].label == L"创作");
    CHECK(graph.ganttRows[4].section);
    CHECK(graph.ganttRows[4].label == L"分享");

    wui::RecordingPaintContext recorder;
    const float painted = PaintMermaid(
        recorder, graph, wui::Rect{0.0f, 0.0f, graph.width, graph.height},
        DiagramDesignLightStyle());
    CHECK(painted > 0.0f);
    const std::string& ops = recorder.Text();
    CHECK(Contains(ops, "text \"从想法到作品\""));
    CHECK(Contains(ops, "text \"准备\""));
    CHECK(Contains(ops, "text \"创作\""));
    CHECK(Contains(ops, "text \"分享\""));
    CHECK(Contains(ops, "text \"记录与整理\""));
    CHECK(Contains(ops, "text \"写作与配图\""));
    CHECK(Contains(ops, "text \"检查与导出\""));
    // Day ticks start at the earliest date and cover the 5-day span.
    CHECK(Contains(ops, "text \"10-26\""));
    CHECK(Contains(ops, "text \"10-30\""));
    // Duration labels sit on the task bars.
    CHECK(Contains(ops, "text \"2d\""));
    CHECK(Contains(ops, "text \"1d\""));
    // Source directives never leak into the painted labels.
    CHECK(!Contains(ops, "dateFormat"));
    CHECK(!Contains(ops, "after a"));
    CHECK(!Contains(ops, "section"));
    // Bars and the header band are filled.
    CHECK(Contains(ops, "fillrr "));
    CHECK(Contains(ops, "line ("));
}

TEST("mermaid: cards paint a hairline border and layered micro-shadow") {
    const std::string src =
        "flowchart LR\n"
        "  A[开始] --> B{判断}\n"
        "  B -->|是| C((完成))\n";
    MermaidGraph graph = ParseMermaid(src);
    CHECK(graph.valid);
    LayoutMermaid(graph, 600.0f, nullptr);
    wui::RecordingPaintContext recorder;
    PaintMermaid(recorder, graph,
                 wui::Rect{0.0f, 0.0f, 600.0f, graph.height + 20.0f},
                 DiagramDesignLightStyle());
    const std::string& ops = recorder.Text();
    CHECK(Contains(ops, "stroke ")); // 1px hairline card border
    CHECK(Contains(ops, "fill "));   // diamond decision node filled by scanlines
    // Diffuse shadow is drawn as concentric translucent round rects.
    int shadowLayers = 0;
    size_t at = 0;
    while ((at = ops.find("fillrr ", at)) != std::string::npos) {
        const size_t eol = ops.find('\n', at);
        const std::string line = ops.substr(at, eol == std::string::npos
                                                   ? std::string::npos : eol - at);
        const size_t comma = line.rfind(',');
        if (comma != std::string::npos) {
            const float alpha = std::stof(line.substr(comma + 1));
            if (alpha > 0.0f && alpha < 0.5f) ++shadowLayers;
        }
        if (eol == std::string::npos) break;
        at = eol + 1;
    }
    CHECK(shadowLayers >= 15); // 5 layers each for the canvas + 3 card nodes
}

TEST("mermaid: light theme skin follows the editor palette and canvas tint") {
    const wui::ThemePalette palette = MakeThemePalette(Theme::Bloom);
    const wui::Color canvas = Rgb(0xFFF0F5); // Bloom's code-block tint
    const MermaidStyle style = ThemeLightMermaidStyle(palette, canvas);
    CHECK(style.paper == canvas);
    CHECK(style.ink == palette.colors[static_cast<int>(wui::Token::TextPrimary)]);
    CHECK(style.muted == palette.colors[static_cast<int>(wui::Token::TextSecondary)]);
    CHECK(style.accent == palette.colors[static_cast<int>(wui::Token::Accent)]);
    CHECK(style.nodeFill == palette.colors[static_cast<int>(wui::Token::CardBackground)]);
    CHECK(style.cardBorder == palette.colors[static_cast<int>(wui::Token::CardBorder)]);
    // A different theme yields a different canvas ink/accent.
    const wui::ThemePalette neon = MakeThemePalette(Theme::Neon);
    const MermaidStyle other = ThemeLightMermaidStyle(neon, Rgb(0xF1F6FD));
    CHECK(other.paper != style.paper);
    CHECK(other.accent != style.accent);
}

TEST("preview render: sequence, mindmap and gantt mermaid blocks draw in preview") {
    InstallServices();
    auto state = MakeState(
        "```mermaid\n"
        "sequenceDiagram\n"
        "    participant 我 as 写作者\n"
        "    participant 文档 as Markdown\n"
        "    我->>文档: 记下想法\n"
        "    文档-->>我: 呈现结构\n"
        "```\n"
        "\n"
        "```mermaid\n"
        "mindmap\n"
        "  root((一份好文档))\n"
        "    读起来舒服\n"
        "      清楚的标题\n"
        "    写起来顺手\n"
        "      直接编辑\n"
        "```\n"
        "\n"
        "```mermaid\n"
        "gantt\n"
        "    title 从想法到作品\n"
        "    dateFormat YYYY-MM-DD\n"
        "    section 准备\n"
        "    记录与整理 :a, 2026-10-26, 2d\n"
        "    section 创作\n"
        "    写作与配图 :b, after a, 2d\n"
        "```\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 1400.0f});
    preview.ForceLayout(wui::Size{640.0f, 1400.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);

    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, palette);
    const std::string& ops = recorder.Text();
    CHECK(Contains(ops, "text \"写作者\""));
    CHECK(Contains(ops, "text \"记下想法\""));
    CHECK(Contains(ops, "text \"呈现结构\""));
    CHECK(Contains(ops, "text \"一份好文档\""));
    CHECK(Contains(ops, "text \"清楚的标题\""));
    CHECK(Contains(ops, "text \"直接编辑\""));
    CHECK(Contains(ops, "text \"从想法到作品\""));
    CHECK(Contains(ops, "text \"记录与整理\""));
    CHECK(Contains(ops, "text \"写作与配图\""));
    // Source syntax stays hidden while the diagram is rendered.
    CHECK(!Contains(ops, "sequenceDiagram"));
    CHECK(!Contains(ops, "participant"));
    CHECK(!Contains(ops, "mindmap"));
    CHECK(!Contains(ops, "dateFormat"));
    CHECK(!Contains(ops, "after a"));

    // Clicking a sequence diagram opens its source above the chart.
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + state->rows.Get(0) * 0.5f});
    CHECK_EQ(state->activeVerbatim, (size_t)0);
    wui::RecordingPaintContext editing;
    preview.PaintTree(editing, palette);
    CHECK(Contains(editing.Text(), "sequenceDiagram"));
    CHECK(Contains(editing.Text(), "->>"));
}

TEST("state: SetCodeLanguage rewrites the opening fence and undoes cleanly") {
    auto state = MakeState("```cpp\nint x = 1;\n```\n\n正文\n");
    CHECK(state->doc.blocks.size() >= 2);
    const size_t caretInBody = state->buffer.LineStart(1) + 3;
    state->caret = caretInBody;
    CHECK(state->SetCodeLanguage(0, "python"));
    CHECK(state->buffer.Line(0) == "```python");
    CHECK(state->buffer.Line(1) == "int x = 1;");
    CHECK(state->buffer.Line(2) == "```");
    CHECK(state->dirty);
    CHECK(state->doc.blocks[0].language == "python");
    // The caret stays on the same character of the code body ("python" is
    // three bytes longer than "cpp").
    CHECK_EQ(state->caret, caretInBody + 3);
    // Choosing the language the block already has changes nothing.
    CHECK(!state->SetCodeLanguage(0, "python"));
    state->Undo();
    CHECK(state->buffer.Line(0) == "```cpp");
    // Undo drops the blocks from the edited line on; the frame timer reparses.
    state->ParseBudget(10000, 500.0);
    CHECK(state->doc.blocks[0].language == "cpp");
    // Clearing the language leaves a bare fence.
    CHECK(state->SetCodeLanguage(0, ""));
    CHECK(state->buffer.Line(0) == "```");
    // Indented tilde fences keep their indentation and marker run.
    auto tilde = MakeState("  ~~~js\nlet a = 1;\n  ~~~\n");
    CHECK(tilde->SetCodeLanguage(0, "rust"));
    CHECK(tilde->buffer.Line(0) == "  ~~~rust");
    // Non-code blocks are refused.
    auto plain = MakeState("普通段落\n");
    CHECK(!plain->SetCodeLanguage(0, "cpp"));
}

TEST("preview: the code block copy button copies the fenced source") {
    InstallServices();
    auto state = MakeState(
        "```cpp\n"
        "int x = 1;\n"
        "int y = 2;\n"
        "```\n"
        "\n"
        "普通段落\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext rec;
    preview.PaintTree(rec, palette);
    // The button is drawn as two overlapping 7x7 stroked squares.
    int iconSquares = 0;
    float cx = 0.0f, cy = 0.0f;
    std::istringstream lines(rec.Text());
    std::string line;
    while (std::getline(lines, line)) {
        if (line.rfind("stroke ", 0) != 0) continue;
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(line.c_str() + 7, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
            std::abs(w - 7.0f) < 0.5f && std::abs(h - 7.0f) < 0.5f) {
            if (iconSquares == 0) { cx = x + w * 0.5f; cy = y + h * 0.5f; }
            ++iconSquares;
        }
    }
    CHECK_EQ(iconSquares, 2);
    g_fakeClipboard.Clear();
    preview.OnPointerDown(wui::Point{cx, cy});
    CHECK_EQ(g_fakeClipboard.GetText(), std::wstring(L"int x = 1;\nint y = 2;"));
    // Clicking the copy button must not move the caret or open an editor.
    CHECK_EQ(state->caret, (size_t)0);
    CHECK_EQ(state->activeVerbatim, static_cast<size_t>(-1));
    // The icon button stays painted on the next frame ("已复制" feedback).
    wui::RecordingPaintContext feedback;
    preview.PaintTree(feedback, palette);
    int feedbackSquares = 0;
    std::istringstream fb(feedback.Text());
    while (std::getline(fb, line)) {
        float x = 0, y = 0, w = 0, h = 0;
        if (line.rfind("stroke ", 0) == 0 &&
            std::sscanf(line.c_str() + 7, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
            std::abs(w - 7.0f) < 0.5f && std::abs(h - 7.0f) < 0.5f) {
            ++feedbackSquares;
        }
    }
    CHECK_EQ(feedbackSquares, 2);
}

TEST("preview: clicking a code block language tag asks for a new language") {
    InstallServices();
    auto state = MakeState(
        "```cpp\n"
        "int x = 1;\n"
        "```\n"
        "\n"
        "```mermaid\n"
        "graph TD\n"
        "  A --> B\n"
        "```\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext plain;
    preview.PaintTree(plain, palette);
    CHECK(Contains(plain.Text(), "text \"cpp ▾\""));
    CHECK(Contains(plain.Text(), "text \"mermaid ▾\""));

    std::vector<size_t> asked;
    preview.OnCodeLanguageRequest = [&](size_t block, wui::Point) { asked.push_back(block); };
    int insertMenus = 0;
    preview.OnContextMenuRequest = [&](wui::Point) { ++insertMenus; };

    // The first block starts at the top pad; its pill sits in the top-right corner.
    preview.OnPointerDown(wui::Point{565.0f, 20.0f});
    CHECK_EQ(asked.size(), (size_t)1);
    CHECK_EQ(asked.back(), (size_t)0);
    // Clicking the pill must not move the caret into the code or open an editor.
    CHECK_EQ(state->caret, (size_t)0);
    CHECK_EQ(state->activeVerbatim, static_cast<size_t>(-1));

    // Hovering the pill repaints it in the hot state.
    wui::RecordingPaintContext beforeHover;
    preview.PaintTree(beforeHover, palette);
    preview.OnPointerMove(wui::Point{565.0f, 20.0f});
    wui::RecordingPaintContext afterHover;
    preview.PaintTree(afterHover, palette);
    CHECK(afterHover.Text() != beforeHover.Text());

    // Right-clicking the pill opens the language picker, not the insert menu.
    preview.OnContextMenu(wui::Point{565.0f, 20.0f});
    CHECK_EQ(asked.size(), (size_t)2);
    CHECK_EQ(insertMenus, 0);

    // A rendered Mermaid block carries the same pill on its diagram box.
    const float secondY = 10.0f + state->rows.Prefix(4);
    preview.OnPointerDown(wui::Point{565.0f, secondY + 14.0f});
    CHECK_EQ(asked.size(), (size_t)3);
    CHECK_EQ(asked.back(), (size_t)1);

    // Clicking the code text itself still places the caret in the block.
    preview.OnPointerDown(wui::Point{80.0f, 40.0f});
    CHECK_EQ(asked.size(), (size_t)3);
    CHECK(state->caret > state->buffer.LineStart(1));
}

TEST("preview: a code block without a language still shows the picker pill") {
    InstallServices();
    auto state = MakeState("```\nplain text\n```\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 400.0f});
    preview.ForceLayout(wui::Size{640.0f, 400.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    CHECK(Contains(recorder.Text(), "text \"纯文本 ▾\""));

    size_t asked = static_cast<size_t>(-1);
    preview.OnCodeLanguageRequest = [&](size_t block, wui::Point) { asked = block; };
    preview.OnPointerDown(wui::Point{565.0f, 20.0f});
    CHECK_EQ(asked, (size_t)0);
}

TEST("preview: arrow keys move one character in an expanded formula source") {
    InstallServices();
    auto state = MakeState("$$\nx中y\n$$\n\n普通段落\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + state->rows.Get(0) * 0.3f});
    preview.SetFocused(true);

    // One press moves one code point: 1 byte for ASCII, 3 for a CJK glyph. The
    // status bar counts code points, so the column always advances by one.
    const size_t start = state->buffer.LineStart(1);
    state->caret = start;
    CHECK(preview.OnKeyDown(wui::KeyRight, 0));
    CHECK_EQ(state->caret, start + 1);
    CHECK(preview.OnKeyDown(wui::KeyRight, 0));
    CHECK_EQ(state->caret, start + 4); // "中" spans three UTF-8 bytes
    CHECK(preview.OnKeyDown(wui::KeyLeft, 0));
    CHECK_EQ(state->caret, start + 1);
    CHECK_EQ(state->buffer.LineOf(state->caret), (size_t)1);
}

TEST("sidebar: header pills, collapse and opening a file") {
    InstallServices();
    const fs::path dir = MakeTempDir("sidebar");
    {
        std::ofstream a(dir / "a.md");
        a << "# A\n";
        std::ofstream b(dir / "b.md");
        b << "# B\n";
    }
    auto state = MakeState("# 标题\n\n## 小节\n");
    auto sidebar = std::make_shared<SidebarWidget>(state);
    sidebar->SetRoot(dir.wstring());
    sidebar->Arrange(wui::Rect{0.0f, 0.0f, 260.0f, 500.0f});

    int toggles = 0;
    sidebar->OnSidebarToggle = [&]() { ++toggles; };
    std::wstring opened;
    sidebar->OnOpenFile = [&](const std::wstring& p) { opened = p; };

    // "目录" pill switches the page back to the file tree; the header pills are the
    // only way to change sidebarPage from the UI.
    state->sidebarPage = 1;
    sidebar->OnPointerDown(wui::Point{40.0f, 17.0f});
    sidebar->OnPointerUp(wui::Point{40.0f, 17.0f});
    CHECK_EQ(state->sidebarPage, 0);
    sidebar->OnPointerDown(wui::Point{100.0f, 17.0f});
    sidebar->OnPointerUp(wui::Point{100.0f, 17.0f});
    CHECK_EQ(state->sidebarPage, 1);

    // Collapse icon occupies the last 28 DIP of the header.
    sidebar->OnPointerDown(wui::Point{238.0f, 17.0f});
    sidebar->OnPointerUp(wui::Point{238.0f, 17.0f});
    CHECK_EQ(toggles, 1);

    // Back to the file tree before clicking a row: the tree only answers on page 0.
    sidebar->OnPointerDown(wui::Point{40.0f, 17.0f});
    sidebar->OnPointerUp(wui::Point{40.0f, 17.0f});
    CHECK_EQ(state->sidebarPage, 0);

    // First row of the file tree opens the first markdown file.
    sidebar->OnPointerDown(wui::Point{120.0f, 49.0f});
    sidebar->OnPointerUp(wui::Point{120.0f, 49.0f});
    CHECK(!opened.empty());
    if (!opened.empty()) CHECK(fs::exists(fs::path(opened)));

    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST("folder ops: name validation and case-insensitive subtree rebasing") {
    using namespace folderops;
    CHECK(IsValidEntryName(L"新建文件夹"));
    CHECK(IsValidEntryName(L"a.b-c_d"));
    CHECK(!IsValidEntryName(L""));
    CHECK(!IsValidEntryName(L"."));
    CHECK(!IsValidEntryName(L".."));
    CHECK(!IsValidEntryName(L"a\\b"));
    CHECK(!IsValidEntryName(L"a/b"));
    CHECK(!IsValidEntryName(L"a:b"));
    CHECK(!IsValidEntryName(L"a*b?c\"<>|"));

    CHECK(EqualsPath(L"D:\\Work\\A\\", L"d:\\work\\a"));
    CHECK(!EqualsPath(L"D:\\Work\\A", L"D:\\Work\\AB"));
    CHECK(IsPathWithin(L"D:\\Work\\A\\sub\\x.md", L"D:\\Work\\A"));
    CHECK(!IsPathWithin(L"D:\\Work\\AB\\x.md", L"D:\\Work\\A"));
    CHECK(!IsPathWithin(L"D:\\Work\\A", L"D:\\Work\\A"));
    CHECK(IsPathAtOrWithin(L"D:\\Work\\A", L"D:\\Work\\A"));

    CHECK(RebaseWithin(L"D:\\Work\\A\\sub\\x.md", L"D:\\Work\\A", L"D:\\Work\\B") ==
          L"D:\\Work\\B\\sub\\x.md");
    CHECK(RebaseWithin(L"D:\\Work\\A", L"D:\\Work\\A", L"D:\\Work\\B") == L"D:\\Work\\B");
    CHECK(RebaseWithin(L"D:\\Work\\Other\\x.md", L"D:\\Work\\A", L"D:\\Work\\B") ==
          L"D:\\Work\\Other\\x.md");
}

TEST("sidebar: right-click on folder tab opens folder menu, on row opens item menu") {
    InstallServices();
    const fs::path dir = MakeTempDir("sidebar-menu");
    {
        std::ofstream a(dir / "note.md");
        a << "# Note\n";
    }
    auto state = MakeState("# 标题\n");
    auto sidebar = std::make_shared<SidebarWidget>(state);
    sidebar->SetRoot(dir.wstring());
    sidebar->Arrange(wui::Rect{0.0f, 0.0f, 260.0f, 500.0f});
    state->sidebarPage = 0;

    int folderMenu = 0, itemMenu = 0;
    std::wstring itemPath;
    wui::Point folderAnchor{};
    sidebar->OnFolderContextMenu = [&](wui::Point a) { ++folderMenu; folderAnchor = a; };
    sidebar->OnContextMenuRequest = [&](const std::wstring& p, wui::Point) {
        ++itemMenu; itemPath = p;
    };

    // "目录" pill area (y 4..30, x 12..68) triggers the folder-level menu.
    sidebar->OnContextMenu(wui::Point{40.0f, 17.0f});
    CHECK_EQ(folderMenu, 1);
    CHECK_EQ(itemMenu, 0);
    CHECK_EQ(folderAnchor.x, 40.0f);
    CHECK_EQ(folderAnchor.y, 17.0f);

    // Blank area below the single tree row also triggers the folder-level menu.
    sidebar->OnContextMenu(wui::Point{120.0f, 120.0f});
    CHECK_EQ(folderMenu, 2);

    // The first tree row (y 36..62) triggers the item-specific menu.
    sidebar->OnContextMenu(wui::Point{120.0f, 49.0f});
    CHECK_EQ(itemMenu, 1);
    CHECK(itemPath == (dir / "note.md").wstring());

    // Outline page does not offer the folder menu.
    state->sidebarPage = 1;
    sidebar->OnContextMenu(wui::Point{40.0f, 17.0f});
    CHECK_EQ(folderMenu, 2);

    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST("sidebar: inline rename selects stem, commits on Enter and cancels on Escape") {
    InstallServices();
    const fs::path dir = MakeTempDir("sidebar-inline");
    {
        std::ofstream a(dir / "sample.md");
        a << "# Sample\n";
    }
    auto state = MakeState("# 标题\n");
    auto sidebar = std::make_shared<SidebarWidget>(state);
    sidebar->SetRoot(dir.wstring());
    sidebar->Arrange(wui::Rect{0.0f, 0.0f, 260.0f, 500.0f});
    state->sidebarPage = 0;

    std::wstring committedParent, committedOld, committedNew;
    int commits = 0;
    sidebar->OnInlineCommit = [&](const std::wstring& parent, const std::wstring& oldName,
                                  const std::wstring& newName, bool) {
        committedParent = parent; committedOld = oldName; committedNew = newName;
        ++commits;
        return true;
    };

    const std::wstring path = (dir / "sample.md").wstring();
    sidebar->BeginRename(path);
    CHECK(sidebar->InlineEditing());
    CHECK(sidebar->Focusable());

    // Typing replaces the stem selection while preserving ".md".
    CHECK(sidebar->OnChar(L'X'));
    CHECK(sidebar->OnChar(L'Y'));
    CHECK(sidebar->OnKeyDown(wui::KeyReturn, 0));
    CHECK(!sidebar->InlineEditing());
    CHECK_EQ(commits, 1);
    CHECK(committedParent == path);
    CHECK(committedOld == L"sample.md");
    CHECK(committedNew == L"XY.md");

    // Escape discards the edit without invoking the commit callback.
    sidebar->BeginRename(path);
    CHECK(sidebar->OnChar(L'Z'));
    CHECK(sidebar->OnKeyDown(wui::KeyEscape, 0));
    CHECK(!sidebar->InlineEditing());
    CHECK_EQ(commits, 1);

    // New-folder creation passes the parent dir and an empty oldName.
    sidebar->BeginCreateFolder(dir.wstring());
    CHECK(sidebar->InlineEditing());
    CHECK(sidebar->OnChar(L'a'));
    CHECK(sidebar->OnChar(L'b'));
    CHECK(sidebar->OnKeyDown(wui::KeyReturn, 0));
    CHECK(!sidebar->InlineEditing());
    CHECK_EQ(commits, 2);
    CHECK(committedParent == dir.wstring());
    CHECK(committedOld.empty());
    CHECK(committedNew == L"ab");

    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST("sidebar: hover reports the full path of a tree row") {
    InstallServices();
    const fs::path dir = MakeTempDir("sidebar-hover");
    {
        std::ofstream a(dir / "note.md");
        a << "# Note\n";
    }
    auto state = MakeState("# 标题\n");
    auto sidebar = std::make_shared<SidebarWidget>(state);
    sidebar->SetRoot(dir.wstring());
    sidebar->Arrange(wui::Rect{0.0f, 0.0f, 260.0f, 500.0f});
    state->sidebarPage = 0;

    std::wstring hovered;
    int clears = 0;
    sidebar->OnItemHover = [&](int index, wui::Point) {
        if (index < 0) { ++clears; hovered.clear(); }
        else hovered = sidebar->ItemPath(static_cast<size_t>(index));
    };

    sidebar->OnPointerMove(wui::Point{120.0f, 49.0f});
    CHECK(hovered == (dir / "note.md").wstring());
    sidebar->OnPointerMove(wui::Point{40.0f, 17.0f});
    CHECK(hovered.empty());
    CHECK_EQ(clears, 1);

    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST("theme: seven visible themes, no duplicates and GoldPrint excluded") {
    std::unordered_set<int> seen;
    for (const Theme t : kVisibleThemes) {
        CHECK(t != Theme::GoldPrint);
        CHECK(seen.insert(static_cast<int>(t)).second);
        CHECK(wcslen(ThemeName(t)) > 0);
    }
    CHECK_EQ(kVisibleThemes.size(), 7u);
    CHECK_EQ(seen.size(), 7u);
}

TEST("theme: 素白 uses a Word-like white page with blue accent") {
    CHECK_EQ(std::wstring(ThemeName(Theme::EyeCare)), L"素白");
    CHECK_EQ(std::wstring(ThemeShortName(Theme::EyeCare)), L"素白");
    const wui::ThemePalette p = MakeThemePalette(Theme::EyeCare);
    const auto color = [&](wui::Token t) { return p.colors[static_cast<int>(t)]; };
    CHECK_NEAR(color(wui::Token::AppBackground).r, 1.0f, 0.001f);
    CHECK_NEAR(color(wui::Token::AppBackground).g, 1.0f, 0.001f);
    CHECK_NEAR(color(wui::Token::AppBackground).b, 1.0f, 0.001f);
    CHECK_NEAR(color(wui::Token::CardBackground).r, 1.0f, 0.001f);
    // Word blue: blue channel clearly dominates red.
    CHECK(color(wui::Token::Accent).b > color(wui::Token::Accent).r + 0.3f);
    CHECK(!ThemeIsDark(Theme::EyeCare));
}

TEST("sidebar: outline and footnotes stay in sync while the parser streams") {
    InstallServices();
    auto state = std::make_shared<AppState>();
    state->showWelcome = false;
    state->mode = Mode::Preview;
    state->sidebarPage = 1;
    state->SetText(
        "# 一级\n"
        "\n"
        "段落\n"
        "=====\n"
        "\n"
        "## 二级\n"
        "\n"
        "正文引用[^b]与[^a]。\n"
        "\n"
        "[^a]: 脚注甲\n"
        "[^b]: 脚注乙\n");

    auto sidebar = std::make_shared<SidebarWidget>(state);
    sidebar->Arrange(wui::Rect{0.0f, 0.0f, 260.0f, 500.0f});
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);

    // Feed the parser one line per frame and paint between frames, like the
    // streaming open of a large file: the incremental outline and footnote
    // caches must not lose a heading or a definition that arrives mid-stream,
    // including the setext underline that turns the previous paragraph into a
    // heading without changing the block count.
    for (int i = 0; i < 40; ++i) {
        state->ParseBudget(1, 0.0);
        wui::RecordingPaintContext paint;
        preview.ForceLayout(wui::Size{640.0f, 700.0f});
        preview.PaintTree(paint, palette);
        wui::RecordingPaintContext side;
        sidebar->ForceLayout(wui::Size{260.0f, 500.0f});
        sidebar->PaintTree(side, palette);
    }

    wui::RecordingPaintContext outline;
    sidebar->ForceLayout(wui::Size{260.0f, 500.0f});
    sidebar->PaintTree(outline, palette);
    const std::string& sideOps = outline.Text();
    CHECK(Contains(sideOps, "一级"));
    CHECK(Contains(sideOps, "段落"));
    CHECK(Contains(sideOps, "二级"));

    std::vector<size_t> jumps;
    sidebar->OnOutlineJump = [&](size_t line) { jumps.push_back(line); };
    for (int row = 0; row < 3; ++row) {
        const float y = 36.0f + 26.0f * static_cast<float>(row) + 13.0f;
        sidebar->OnPointerDown(wui::Point{120.0f, y});
        sidebar->OnPointerUp(wui::Point{120.0f, y});
    }
    CHECK_EQ(jumps.size(), 3u);
    if (jumps.size() == 3) {
        CHECK_EQ(jumps[0], 0u);
        CHECK_EQ(jumps[1], 2u); // setext heading begins at its paragraph
        CHECK_EQ(jumps[2], 5u);
    }

    wui::RecordingPaintContext rendered;
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.PaintTree(rendered, palette);
    const std::string& ops = rendered.Text();
    CHECK(Contains(ops, "text \"[1]\""));
    CHECK(Contains(ops, "text \"[2]\""));
    CHECK(Contains(ops, "脚注甲"));
    CHECK(Contains(ops, "脚注乙"));
    CHECK(ops.find("脚注乙") < ops.find("脚注甲"));
}

TEST("editor: typing, newline, backspace and undo") {
    InstallServices();
    auto state = MakeState("ab");
    SourceEditorWidget editor(state);
    editor.Arrange(wui::Rect{0.0f, 0.0f, 400.0f, 300.0f});
    state->caret = state->buffer.Size(); // caret after "ab"

    CHECK(editor.OnChar(L'c'));
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("abc"));

    CHECK(editor.OnKeyDown(VK_RETURN, 0));
    CHECK_EQ(state->buffer.LineCount(), 2u);

    CHECK(editor.OnKeyDown(VK_BACK, 0));
    CHECK_EQ(state->buffer.LineCount(), 1u);
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("abc"));

    CHECK(editor.OnKeyDown('Z', wui::ModCtrl));
    CHECK_EQ(state->buffer.LineCount(), 2u); // undo restored the newline

    CHECK(editor.OnKeyDown('Y', wui::ModCtrl));
    CHECK_EQ(state->buffer.LineCount(), 1u); // redo removed it again
}

TEST("editor: select all and copy reaches the clipboard") {
    InstallServices();
    auto state = MakeState("hello\nworld");
    SourceEditorWidget editor(state);
    editor.Arrange(wui::Rect{0.0f, 0.0f, 400.0f, 300.0f});

    CHECK(editor.OnKeyDown('A', wui::ModCtrl));
    CHECK(state->selAnchor != static_cast<size_t>(-1));
    CHECK(editor.OnKeyDown('C', wui::ModCtrl));
    CHECK_EQ(g_fakeClipboard.GetText(), std::wstring(L"hello\nworld"));
}

TEST("editor: IME composition commits as text") {
    InstallServices();
    auto state = MakeState("");
    SourceEditorWidget editor(state);
    editor.Arrange(wui::Rect{0.0f, 0.0f, 400.0f, 300.0f});
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);

    editor.SetComposition(L"zhong");
    CHECK(editor.Composing());
    editor.CommitComposition(L"中");
    CHECK(!editor.Composing());
    CHECK_EQ(state->buffer.Size(), 3u); // one CJK code point in UTF-8
    CHECK_EQ(state->buffer.Slice(0, 3), std::string("中"));
}

TEST("editor: pointer press places the caret and drag selects") {
    InstallServices();
    auto state = MakeState("first line\nsecond line");
    SourceEditorWidget editor(state);
    editor.Arrange(wui::Rect{0.0f, 0.0f, 600.0f, 400.0f});
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);

    // Second line, a few characters in.
    editor.OnPointerDown(wui::Point{40.0f, 8.0f + 21.0f + 5.0f});
    CHECK(state->caret > 0u);
    editor.OnPointerMove(wui::Point{120.0f, 8.0f + 21.0f + 5.0f});
    editor.OnPointerUp(wui::Point{120.0f, 8.0f + 21.0f + 5.0f});
    CHECK(state->selAnchor != static_cast<size_t>(-1) || state->caret > 0u);
    CHECK(state->buffer.LineOf(state->caret) == 1u);
}

TEST("find: replace bar keeps counter, fields and buttons on separate rects") {
    InstallServices();
    auto state = MakeState("alpha beta alpha gamma alpha");
    state->findOpen = true;
    state->findTab = 1; // unfolded replace row
    state->findText = L"alpha";
    state->replaceText = L"omega";
    state->RefreshFindMatches();
    state->FindNext(true);

    FindBarWidget find(state);
    find.Arrange(wui::Rect{0.0f, 500.0f, find.CardWidth(), find.CardHeight()});
    wui::RecordingPaintContext rec;
    find.OnPaint(rec, MakeThemePalette(kDefaultTheme));
    const std::string& ops = rec.Text();

    const auto rectOf = [&](const std::string& needle) -> wui::Rect {
        const size_t at = ops.find("text \"" + needle + "\" ");
        CHECK(at != std::string::npos);
        if (at == std::string::npos) return {};
        const size_t p = at + needle.size() + 8;
        float x, y, w, h;
        CHECK(sscanf(ops.c_str() + p, "%f %f %f %f", &x, &y, &w, &h) == 4);
        return {x, y, w, h};
    };

    // Counter sits inside the find field on the top row; replace input and its
    // buttons live on the row below and never share the counter's pixels.
    const wui::Rect counter = rectOf("1 / 3");
    const wui::Rect findField = find.FieldRect(FindBarWidget::Field::Find);
    const wui::Rect replaceField = find.FieldRect(FindBarWidget::Field::Replace);
    const wui::Rect replaceBtn = find.ButtonRect(FindBarWidget::Button::ReplaceOne);
    const wui::Rect replaceAllBtn = find.ButtonRect(FindBarWidget::Button::ReplaceAll);
    CHECK(counter.y >= findField.y && counter.Bottom() <= findField.Bottom() + 0.5f);
    CHECK(counter.Right() <= findField.Right() + 0.5f);
    CHECK(replaceField.y >= findField.Bottom());
    CHECK(replaceField.y == replaceBtn.y);
    CHECK(replaceField.y == replaceAllBtn.y);
    CHECK(replaceField.x + replaceField.w <= replaceBtn.x);
    CHECK(replaceBtn.x + replaceBtn.w <= replaceAllBtn.x);
    // Regex toggle and navigation buttons sit on the find row right of the field.
    const wui::Rect regexBtn = find.ButtonRect(FindBarWidget::Button::Regex);
    const wui::Rect nextBtn = find.ButtonRect(FindBarWidget::Button::Next);
    CHECK(regexBtn.y == nextBtn.y);
    CHECK(regexBtn.x >= findField.Right());

    // Clicking 全部替换 through the painted button rect replaces every hit.
    const wui::Point allCenter{replaceAllBtn.x + replaceAllBtn.w * 0.5f,
                               replaceAllBtn.y + replaceAllBtn.h * 0.5f};
    find.OnPointerDown(allCenter);
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()),
             std::string("omega beta omega gamma omega"));
}


TEST("find: match counting, next and replace all") {
    InstallServices();
    auto state = MakeState("alpha beta alpha gamma alpha");
    state->findOpen = true;
    state->findText = L"alpha";
    state->RefreshFindMatches();
    CHECK_EQ(state->findMatches.size(), 3u);
    CHECK_EQ(state->findMatchCount, 3u);

    CHECK(state->FindNext(true));
    CHECK_EQ(state->findHit, 1u);
    CHECK_EQ(state->findPos, 0u);
    CHECK(state->FindNext(true));
    CHECK_EQ(state->findPos, 11u);

    const size_t replaced = state->ReplaceAll(L"omega");
    CHECK_EQ(replaced, 3u);
    const std::string text = state->buffer.Slice(0, state->buffer.Size());
    CHECK(Contains(text, "omega beta omega gamma omega"));
    CHECK(!Contains(text, "alpha"));
}

TEST("find: active field paints a caret and typing follows the visible tab") {
    InstallServices();
    auto state = MakeState("alpha alpha");
    state->findOpen = true;
    state->findTab = 0;
    state->findText = L"alpha";

    FindBarWidget find(state);
    find.Arrange(wui::Rect{0.0f, 0.0f, find.CardWidth(), find.CardHeight()});
    wui::RecordingPaintContext rec;
    find.OnPaint(rec, MakeThemePalette(kDefaultTheme));
    const std::string& ops = rec.Text();
    size_t lineOps = 0;
    for (size_t pos = 0; (pos = ops.find("line (", pos)) != std::string::npos; pos += 6) {
        ++lineOps;
    }
    CHECK(lineOps >= 1);                 // insertion caret line
    CHECK(Contains(ops, "stroke "));      // focus ring around the active input
    CHECK(Contains(ops, "ellipse "));     // magnifier glyph

    // With the replace row folded, Tab must not move typing into the hidden box.
    CHECK(find.OnKeyDown(VK_TAB, 0));
    CHECK(find.OnChar(L'b'));
    CHECK_EQ(state->findText, std::wstring(L"alphab"));
    CHECK(state->replaceText.empty());

    const auto center = [](wui::Rect r) {
        return wui::Point{r.x + r.w * 0.5f, r.y + r.h * 0.5f};
    };
    // Unfold via the chevron, click the replace field, typing goes there.
    find.OnPointerDown(center(find.ButtonRect(FindBarWidget::Button::ToggleReplace)));
    CHECK_EQ(state->findTab, 1);
    find.Arrange(wui::Rect{0.0f, 0.0f, find.CardWidth(), find.CardHeight()});
    const wui::Rect rf = find.FieldRect(FindBarWidget::Field::Replace);
    find.OnPointerDown(wui::Point{rf.x + 12.0f, rf.y + 14.0f});
    CHECK(find.ImeCaret().y > find.FieldRect(FindBarWidget::Field::Find).Bottom());
    find.OnChar(L'x');
    CHECK_EQ(state->replaceText, std::wstring(L"x"));

    // Click back into the find field: typing returns to the find box.
    const wui::Rect ff = find.FieldRect(FindBarWidget::Field::Find);
    find.OnPointerDown(wui::Point{ff.x + ff.w - 20.0f, ff.y + 14.0f});
    CHECK(find.OnKeyDown(wui::KeyEnd, 0));
    find.OnChar(L'c');
    CHECK_EQ(state->findText, std::wstring(L"alphabc"));
    CHECK_EQ(state->replaceText, std::wstring(L"x"));

    // Folding the replace row redirects typing back to find immediately.
    find.OnPointerDown(center(find.ButtonRect(FindBarWidget::Button::ToggleReplace)));
    CHECK_EQ(state->findTab, 0);
    find.OnChar(L'd');
    CHECK_EQ(state->findText, std::wstring(L"alphabcd"));
}


TEST("find: matches and marks paint visible highlight bands in source and preview") {
    InstallServices();
    auto state = MakeState("alpha beta alpha gamma alpha\n");
    state->mode = Mode::Split;
    state->showWelcome = false;
    SourceEditorWidget editor(state);
    editor.Arrange(wui::Rect{0.0f, 0.0f, 600.0f, 300.0f});
    editor.ForceLayout(wui::Size{600.0f, 300.0f});
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 300.0f});
    preview.ForceLayout(wui::Size{640.0f, 300.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    state->findOpen = false;

    const auto addedFills = [](const std::string& plain, const std::string& lit) {
        const auto before = FillOps(plain);
        std::vector<std::string> out;
        for (const auto& line : FillOps(lit)) {
            if (std::find(before.begin(), before.end(), line) != before.end()) continue;
            out.push_back(line);
        }
        return out;
    };
    const auto uniqueColors = [](const std::vector<std::string>& fills) {
        std::vector<std::string> colors;
        for (const auto& line : fills) {
            const size_t sp = line.rfind(' ');
            if (sp == std::string::npos) continue;
            const std::string color = line.substr(sp + 1);
            if (std::find(colors.begin(), colors.end(), color) == colors.end()) {
                colors.push_back(color);
            }
        }
        return colors;
    };

    wui::RecordingPaintContext plainSource;
    editor.PaintTree(plainSource, palette);
    wui::RecordingPaintContext plainPreview;
    preview.PaintTree(plainPreview, palette);

    state->findOpen = true;
    state->findText = L"alpha";
    state->RefreshFindMatches();
    CHECK(state->FindNext(true));
    state->selAnchor = static_cast<size_t>(-1); // keep the selection band out of the comparison

    wui::RecordingPaintContext litSource;
    editor.PaintTree(litSource, palette);
    wui::RecordingPaintContext litPreview;
    preview.PaintTree(litPreview, palette);
    const auto sourceFills = addedFills(plainSource.Text(), litSource.Text());
    const auto previewFills = addedFills(plainPreview.Text(), litPreview.Text());
    CHECK(sourceFills.size() >= 3);   // three matches, one of them the active hit
    CHECK(previewFills.size() >= 3);
    // Hits and the active hit use two distinct theme colours in both views.
    CHECK_EQ(uniqueColors(sourceFills).size(), 2u);
    CHECK_EQ(uniqueColors(previewFills).size(), 2u);

    // Preview bands must be emitted before the text so the glyphs stay crisp
    // on top of the highlight instead of being tinted by it.
    CHECK(!previewFills.empty());
    if (!previewFills.empty()) {
        const size_t bandAt = litPreview.Text().find(previewFills.front());
        const size_t firstText = litPreview.Text().find("text \"");
        CHECK(bandAt != std::string::npos);
        CHECK(firstText == std::string::npos || bandAt < firstText);
    }

    // Bookmark the first hit, move to the second: a third mark colour appears.
    CHECK(state->FindNext(false));
    state->ToggleMark();
    state->FindNext(true);
    state->selAnchor = static_cast<size_t>(-1);
    wui::RecordingPaintContext markedSource;
    editor.PaintTree(markedSource, palette);
    wui::RecordingPaintContext markedPreview;
    preview.PaintTree(markedPreview, palette);
    CHECK_EQ(uniqueColors(addedFills(plainSource.Text(), markedSource.Text())).size(), 3u);
    CHECK_EQ(uniqueColors(addedFills(plainPreview.Text(), markedPreview.Text())).size(), 3u);

    // Closing the find bar drops the search hits but keeps the bookmark band.
    state->findOpen = false;
    wui::RecordingPaintContext closedSource;
    editor.PaintTree(closedSource, palette);
    wui::RecordingPaintContext closedPreview;
    preview.PaintTree(closedPreview, palette);
    const SearchPalette paper = MakeSearchPalette(Theme::Paper);
    const SearchPalette bloom = MakeSearchPalette(Theme::Bloom);
    char markColor[64];
    snprintf(markColor, sizeof(markColor), "%.3f,%.3f,%.3f,%.3f",
             paper.mark.r, paper.mark.g, paper.mark.b, paper.mark.a);
    const auto closedSourceColors = uniqueColors(addedFills(plainSource.Text(), closedSource.Text()));
    const auto closedPreviewFills = addedFills(plainPreview.Text(), closedPreview.Text());
    const auto closedPreviewColors = uniqueColors(closedPreviewFills);
    CHECK_EQ(closedSourceColors.size(), 1u);
    CHECK_EQ(closedPreviewColors.size(), 1u);
    if (!closedSourceColors.empty()) CHECK_EQ(closedSourceColors[0], std::string(markColor));
    if (!closedPreviewColors.empty()) CHECK_EQ(closedPreviewColors[0], std::string(markColor));
    // The persistent band is still drawn under the preview text.
    if (!closedPreviewFills.empty()) {
        const size_t bandAt = closedPreview.Text().find(closedPreviewFills.front());
        const size_t firstText = closedPreview.Text().find("text \"");
        CHECK(bandAt != std::string::npos);
        CHECK(firstText == std::string::npos || bandAt < firstText);
    }

    // The highlight palette follows the theme accent instead of fixed colours.
    CHECK(paper.match.r != paper.current.r || paper.match.g != paper.current.g);
    CHECK(paper.mark.r != paper.match.r || paper.mark.g != paper.match.g);
    CHECK(paper.match.g != bloom.match.g || paper.current.r != bloom.current.r);
}

TEST("find: next and previous reveal the matched line and scroll the preview") {
    InstallServices();
    std::string text;
    for (int i = 0; i < 160; ++i) {
        if (i == 0 || i == 120) text += "alpha line\n";
        else text += "line " + std::to_string(i) + "\n";
    }
    auto state = MakeState(text);
    state->mode = Mode::Preview;
    state->showWelcome = false;
    state->ParseBudget(100000, 0.0);
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 200.0f});
    preview.ForceLayout(wui::Size{640.0f, 200.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, palette);
    }
    state->findOpen = true;
    state->findTab = 0;
    state->findText = L"alpha";
    state->RefreshFindMatches();
    CHECK_EQ(state->findMatches.size(), 2u);
    state->findHit = 0;

    FindBarWidget find(state);
    std::vector<size_t> revealed;
    find.OnRevealLine = [&](size_t line) {
        revealed.push_back(line);
        preview.RevealLine(line);
    };
    find.Arrange(wui::Rect{0.0f, 0.0f, 600.0f, 148.0f});

    CHECK(find.OnKeyDown(wui::KeyDown, 0)); // 下一个 -> line 0
    CHECK(find.OnKeyDown(wui::KeyDown, 0)); // 下一个 -> line 120
    CHECK_EQ(revealed.size(), 2u);
    if (revealed.size() == 2) {
        CHECK_EQ(revealed[0], 0u);
        CHECK_EQ(revealed[1], 120u);
    }
    for (int i = 0; i < 4; ++i) {
        wui::RecordingPaintContext rec;
        preview.PaintTree(rec, palette);
    }
    // The status line moved to line 121 (1-based); the preview must scroll too.
    CHECK_EQ(state->buffer.LineOf(state->caret), 120u);
    CHECK(state->previewScroll > 100.0f);

    CHECK(find.OnKeyDown(wui::KeyUp, 0)); // 上一个 -> line 0
    CHECK_EQ(revealed.size(), 3u);
    if (revealed.size() == 3) CHECK_EQ(revealed[2], 0u);
    for (int i = 0; i < 4; ++i) {
        wui::RecordingPaintContext rec;
        preview.PaintTree(rec, palette);
    }
    CHECK_EQ(state->buffer.LineOf(state->caret), 0u);
    CHECK(state->previewScroll < 100.0f);
}

TEST("find: find row buttons share uniform 26px size and 4px pitch without mark buttons") {
    InstallServices();
    auto state = MakeState("alpha alpha alpha");
    state->findOpen = true;
    state->findTab = 0;
    state->findText = L"alpha";
    state->RefreshFindMatches();
    CHECK(state->FindNext(true));
    state->ToggleMark();
    CHECK_EQ(state->findMarks.size(), 1u);

    FindBarWidget find(state);
    find.Arrange(wui::Rect{0.0f, 0.0f, find.CardWidth(), find.CardHeight()});
    wui::RecordingPaintContext rec;
    find.OnPaint(rec, MakeThemePalette(kDefaultTheme));
    CHECK(!Contains(rec.Text(), "text \"1\" "));

    const wui::Rect regex = find.ButtonRect(FindBarWidget::Button::Regex);
    const wui::Rect prev = find.ButtonRect(FindBarWidget::Button::Prev);
    const wui::Rect next = find.ButtonRect(FindBarWidget::Button::Next);
    const wui::Rect close = find.ButtonRect(FindBarWidget::Button::Close);
    for (const wui::Rect r : {regex, prev, next, close}) {
        CHECK(r.w == 26.0f);
        CHECK(r.h == 26.0f);
        CHECK(r.y == regex.y);
    }
    CHECK(prev.x - regex.Right() == 4.0f);
    CHECK(next.x - prev.Right() == 4.0f);
    CHECK(close.x - next.Right() == 4.0f);
}


TEST("find: selecting text in an input paints a selection range") {
    InstallServices();
    auto state = MakeState("alpha beta alpha");
    state->findOpen = true;
    state->findTab = 1;
    state->findText = L"alpha";
    state->replaceText = L"omega";

    FindBarWidget find(state);
    find.Arrange(wui::Rect{0.0f, 0.0f, find.CardWidth(), find.CardHeight()});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    const wui::Rect rf = find.FieldRect(FindBarWidget::Field::Replace);

    // Drag across the replace field: selection runs from index 0 to its end.
    find.OnPointerDown(wui::Point{rf.x + 8.0f, rf.y + 14.0f});
    find.OnPointerMove(wui::Point{rf.x + rf.w - 12.0f, rf.y + 14.0f});
    find.OnPointerUp(wui::Point{rf.x + rf.w - 12.0f, rf.y + 14.0f});
    wui::RecordingPaintContext rec;
    find.OnPaint(rec, palette);
    const std::string& ops = rec.Text();
    const size_t fillAt = ops.find(",0.320"); // accent selection band
    const size_t textAt = ops.find("text \"omega\"");
    CHECK(fillAt != std::string::npos);
    CHECK(textAt != std::string::npos);
    CHECK(fillAt != std::string::npos && textAt != std::string::npos && fillAt < textAt);

    // Typing replaces the selected range instead of appending.
    CHECK(find.OnChar(L'X'));
    CHECK_EQ(state->replaceText, std::wstring(L"X"));

    // Ctrl+A selects everything, Backspace clears it, typing inserts at the caret.
    CHECK(find.OnKeyDown('A', wui::ModCtrl));
    CHECK(find.OnKeyDown(VK_BACK, 0));
    CHECK(state->replaceText.empty());
    for (wchar_t ch : std::wstring(L"abcd")) CHECK(find.OnChar(ch));
    CHECK_EQ(state->replaceText, std::wstring(L"abcd"));
    find.OnPointerDown(wui::Point{rf.x + 8.0f, rf.y + 14.0f}); // caret before 'a'
    CHECK(find.OnChar(L'Z'));
    CHECK_EQ(state->replaceText, std::wstring(L"Zabcd"));
}


TEST("find: clipboard paste works in the replace and find inputs") {
    InstallServices();
    auto state = MakeState("alpha beta alpha");
    state->findOpen = true;
    state->findTab = 1;
    state->findText = L"alpha";
    state->replaceText = L"old";

    FindBarWidget find(state);
    find.Arrange(wui::Rect{0.0f, 0.0f, find.CardWidth(), find.CardHeight()});
    const auto clipboard = []() { return wui::ClipboardSystem::Get(); };
    const wui::Rect rf = find.FieldRect(FindBarWidget::Field::Replace);

    find.OnPointerDown(wui::Point{rf.x + 8.0f, rf.y + 14.0f}); // focus the replace field
    find.OnKeyDown('A', wui::ModCtrl);
    if (auto* cb = clipboard()) cb->SetText(L"omega");
    CHECK(find.OnKeyDown('V', wui::ModCtrl));
    CHECK_EQ(state->replaceText, std::wstring(L"omega"));

    // Multi-line clipboard text is flattened for the single-line input.
    if (auto* cb = clipboard()) cb->SetText(L"one\ntwo\r\nthree\tfour");
    find.OnKeyDown('A', wui::ModCtrl);
    CHECK(find.OnKeyDown('V', wui::ModCtrl));
    CHECK_EQ(state->replaceText, std::wstring(L"one two three four"));

    // Selecting the whole value and cutting clears the field.
    find.OnPointerDown(wui::Point{rf.x + 8.0f, rf.y + 14.0f});
    find.OnPointerMove(wui::Point{rf.x + rf.w - 20.0f, rf.y + 14.0f});
    find.OnPointerUp(wui::Point{rf.x + rf.w - 20.0f, rf.y + 14.0f});
    find.OnKeyDown('C', wui::ModCtrl);
    if (auto* cb = clipboard()) CHECK_EQ(cb->GetText(), std::wstring(L"one two three four"));
    find.OnKeyDown('X', wui::ModCtrl);
    CHECK(state->replaceText.empty());

    // Paste into the find field searches the pasted query immediately.
    find.OnPointerDown(wui::Point{rf.x + 8.0f, rf.y + 14.0f});
    const wui::Rect ff = find.FieldRect(FindBarWidget::Field::Find);
    find.OnPointerDown(wui::Point{ff.x + 12.0f, ff.y + 14.0f}); // find field row
    if (auto* cb = clipboard()) cb->SetText(L"alpha");
    find.OnKeyDown('A', wui::ModCtrl);
    find.OnKeyDown('V', wui::ModCtrl);
    CHECK_EQ(state->findText, std::wstring(L"alpha"));
    CHECK_EQ(state->findMatchCount, 2u);
}


TEST("find: mark state toggling and clearing still work in AppState") {
    InstallServices();
    auto state = MakeState("alpha beta alpha gamma alpha");
    state->findOpen = true;
    state->findTab = 0;
    state->findText = L"alpha";
    state->RefreshFindMatches();
    CHECK(state->FindNext(true)); // first hit at offset 0

    // AppState mark logic is kept for a future redesign even though the
    // FindBar mark buttons are temporarily removed.
    state->ToggleMark();
    CHECK_EQ(state->findMarks.size(), 1u);
    state->ToggleMark();
    CHECK(state->findMarks.empty());

    state->ToggleMark();          // mark hit #1 (offset 0)
    CHECK(state->FindNext(true)); // focus hit #2
    state->ToggleMark();          // mark hit #2
    CHECK_EQ(state->findMarks.size(), 2u);
    state->ToggleMark();          // unmark only hit #2, keeping hit #1
    CHECK_EQ(state->findMarks.size(), 1u);
    if (!state->findMarks.empty()) CHECK_EQ(state->findMarks[0].first, 0u);
    state->findMarks.clear();
    CHECK(state->findMarks.empty());

    // Stale marks from older snapshots must not come back with no clear button.
    DocSnapshot snap = state->Capture();
    state->findMarks.push_back({0, 5});
    state->Restore(snap);
    CHECK(state->findMarks.empty());
}

TEST("find: find card shows placeholders, counter and foldable replace") {
    InstallServices();
    auto state = MakeState("alpha beta alpha");
    state->findOpen = true;
    state->findTab = 0;

    FindBarWidget find(state);
    find.Arrange(wui::Rect{0.0f, 500.0f, find.CardWidth(), find.CardHeight()});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext emptyRec;
    find.OnPaint(emptyRec, palette);
    // Obsidian-like placeholder and icon row; no legacy tab strip or label prefix.
    CHECK(Contains(emptyRec.Text(), "text \"查找...\""));
    CHECK(!Contains(emptyRec.Text(), "标记备注"));
    CHECK(!Contains(emptyRec.Text(), "text \"0 / 0\""));

    // Empty input reports no counter; non-empty query with zero hits shows 0 / 0.
    state->findText = L"zzz";
    state->RefreshFindMatches();
    find.OnPaint(emptyRec, palette);
    CHECK(Contains(emptyRec.Text(), "text \"0 / 0\""));

    // Folded card height excludes the replace row; unfolded adds one input row.
    CHECK(std::fabs(find.CardHeight() - 40.0f) < 0.01f);
    find.OnPointerDown(wui::Point{find.ButtonRect(FindBarWidget::Button::ToggleReplace).x + 10.0f,
                                  find.ButtonRect(FindBarWidget::Button::ToggleReplace).y + 10.0f});
    CHECK_EQ(state->findTab, 1);
    CHECK(std::fabs(find.CardHeight() - 74.0f) < 0.01f);
    find.Arrange(wui::Rect{0.0f, 500.0f, find.CardWidth(), find.CardHeight()});
    wui::RecordingPaintContext openRec;
    find.OnPaint(openRec, palette);
    CHECK(Contains(openRec.Text(), "text \"替换为...\""));

    // Esc and the close button both dismiss the card.
    find.OnPointerDown(wui::Point{find.ButtonRect(FindBarWidget::Button::Close).x + 12.0f,
                                  find.ButtonRect(FindBarWidget::Button::Close).y + 12.0f});
    CHECK(!state->findOpen);
    state->findOpen = true;
    CHECK(find.OnKeyDown(wui::KeyEscape, 0));
    CHECK(!state->findOpen);
}


TEST("title bar: leaving the strip clears the window button hover") {
    InstallServices();
    auto state = MakeState("body");
    TitleBarWidget title(state);
    title.Arrange(wui::Rect{0.0f, 0.0f, 500.0f, 40.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);

    // Close button hover paints the red danger fill.
    title.OnPointerMove(wui::Point{484.0f, 20.0f});
    wui::RecordingPaintContext hovered;
    title.OnPaint(hovered, palette);
    CHECK(Contains(hovered.Text(), "0.850,0.250,0.270,1.000"));

    // Moving the pointer off the title strip (into the document) must clear it.
    title.OnPointerLeave();
    wui::RecordingPaintContext left;
    title.OnPaint(left, palette);
    CHECK(!Contains(left.Text(), "0.850,0.250,0.270,1.000"));
}

TEST("title bar: window buttons and the split button fire their handlers") {
    InstallServices();
    auto state = MakeState("body");
    auto title = std::make_shared<TitleBarWidget>(state);
    title->Arrange(wui::Rect{0.0f, 0.0f, 500.0f, 40.0f});

    int windowButton = 99;
    int modeClicks = 0;
    title->SetWindowButtonHandler([&](int which) { windowButton = which; });
    title->SetModeButtonHandler([&]() { ++modeClicks; });

    // Close sits in the last 32 DIP of the title bar.
    title->OnPointerDown(wui::Point{484.0f, 20.0f});
    title->OnPointerUp(wui::Point{484.0f, 20.0f});
    CHECK_EQ(windowButton, 1);

    // Mode button: windowWidth - 96 (window buttons) - 34 - 8.
    const float modeX = 500.0f - 96.0f - 34.0f - 8.0f + 17.0f;
    title->OnPointerDown(wui::Point{modeX, 20.0f});
    title->OnPointerUp(wui::Point{modeX, 20.0f});
    CHECK_EQ(modeClicks, 1);
}

// ===========================================================================
// 4. Markdown rendering — a preview paint must emit the expected operations
// ===========================================================================

TEST("preview: dragging across table cells selects a range for copy") {
    InstallServices();
    auto state = MakeState(
        "| 甲 | 乙 | 丙 |\n"
        "| --- | --- | --- |\n"
        "| 1 | 2 | 3 |\n"
        "| 4 | 5 | 6 |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext plain;
    preview.PaintTree(plain, palette);

    // Table starts at TextLeft (66) and y = 10; columns are even thirds of the
    // 498px content width and every row is 40px tall.
    preview.OnPointerDown(wui::Point{80.0f, 70.0f}); // first body row, first cell
    CHECK(state->tableSelActive);
    CHECK_EQ(state->tableSelRow0, 1u);
    CHECK_EQ(state->tableSelRow1, 1u);
    CHECK_EQ(state->tableSelCol0, 0u);
    preview.OnPointerMove(wui::Point{430.0f, 70.0f}); // drag to the third column
    CHECK_EQ(state->tableSelCol1, 2u);
    preview.OnPointerMove(wui::Point{430.0f, 110.0f}); // drag down one row
    CHECK_EQ(state->tableSelRow1, 2u);
    preview.OnPointerUp(wui::Point{430.0f, 110.0f});

    wui::RecordingPaintContext selected;
    preview.PaintTree(selected, palette);
    int added = 0;
    float tallest = 0.0f;
    AddedFills(plain.Text(), selected.Text(), &added, &tallest);
    CHECK(added >= 2); // one highlight band per selected row

    // Clicking outside the table clears the table selection.
    preview.OnPointerDown(wui::Point{80.0f, 200.0f});
    CHECK(!state->tableSelActive);
}

TEST("preview: dragging inside one cell selects its characters, not the cell range") {
    InstallServices();
    auto state = MakeState(
        "| 甲乙丙丁 | 戊己 |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext warm;
    preview.PaintTree(warm, palette);

    // Header row, first cell. With `---` the header is left-aligned, so the
    // painted run starts around x=66; press inside the run and drag forward in
    // that same cell. A press starts a cell selection; moving inside it must
    // switch to a character selection (selAnchor/caret).
    preview.OnPointerDown(wui::Point{70.0f, 30.0f});
    CHECK(state->tableSelActive);
    CHECK(!state->tableTextSel);
    CHECK_EQ(state->selAnchor, static_cast<size_t>(-1));
    const size_t start = state->caret;

    preview.OnPointerMove(wui::Point{110.0f, 30.0f});
    CHECK(state->tableTextSel);
    CHECK_EQ(state->selAnchor, start);
    CHECK(state->caret > start);
    CHECK_EQ(state->tableSelRow0, 0u);
    CHECK_EQ(state->tableSelRow1, 0u);
    preview.OnPointerUp(wui::Point{205.0f, 30.0f});

    // DrawSelectionRows skips table rows, so PaintBlock must paint the
    // character range itself. Compare paints with and without the flag.
    wui::RecordingPaintContext withSel;
    preview.PaintTree(withSel, palette);
    state->tableTextSel = false;
    wui::RecordingPaintContext withoutSel;
    preview.PaintTree(withoutSel, palette);
    state->tableTextSel = true;
    int added = 0;
    float tallest = 0.0f;
    AddedFills(withoutSel.Text(), withSel.Text(), &added, &tallest);
    CHECK(added >= 1);
    // The whole-cell range highlight and its accent border must NOT be painted
    // on top of the character band, otherwise the two translucent fills overlap.
    const auto strokeCount = [](const std::string& text) {
        size_t n = 0, pos = 0;
        while ((pos = text.find("stroke ", pos)) != std::string::npos) { ++n; pos += 7; }
        return n;
    };
    CHECK(strokeCount(withSel.Text()) < strokeCount(withoutSel.Text()));
    // The character band must be a slightly deeper, accent-tinted fill so it
    // does not blend into the pale 0.34 cell-range wash, yet stays light enough
    // not to look heavy. Parse the extra fill's RGBA and require an alpha
    // between the wash and a heavy band, plus a colour that differs from the
    // plain Selection hue.
    const auto extraFill = [](const std::string& a, const std::string& b,
                              float* r, float* g, float* bl, float* al) {
        std::istringstream iss(b);
        std::string line;
        while (std::getline(iss, line)) {
            if (line.rfind("fill ", 0) != 0) continue;
            if (a.find(line) != std::string::npos) continue;
            if (std::sscanf(line.c_str() + 5, "%*f %*f %*f %*f %f,%f,%f,%f",
                            r, g, bl, al) == 4) {
                return true;
            }
        }
        return false;
    };
    float br = 0, bg = 0, bb = 0, ba = 0;
    CHECK(extraFill(withoutSel.Text(), withSel.Text(), &br, &bg, &bb, &ba));
    CHECK(ba >= 0.45f && ba <= 0.60f); // a notch above the 0.34 wash, not heavy
    const wui::Color selBase = palette.colors[static_cast<int>(wui::Token::Selection)];
    CHECK(std::fabs(br - selBase.r) + std::fabs(bg - selBase.g) +
              std::fabs(bb - selBase.b) > 0.05f);

    // Moving into another cell returns to range selection.
    preview.OnPointerDown(wui::Point{70.0f, 30.0f});
    preview.OnPointerMove(wui::Point{430.0f, 70.0f});
    CHECK(!state->tableTextSel);
    CHECK_EQ(state->selAnchor, static_cast<size_t>(-1));
}

TEST("preview: right-clicking a table cell opens the table menu") {
    InstallServices();
    auto state = MakeState(
        "| 甲 | 乙 |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n"
        "\n"
        "普通段落\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    int tableMenus = 0, insertMenus = 0;
    preview.OnTableContextMenuRequest = [&](wui::Point) { ++tableMenus; };
    preview.OnContextMenuRequest = [&](wui::Point) { ++insertMenus; };

    preview.OnContextMenu(wui::Point{100.0f, 70.0f}); // body cell
    CHECK_EQ(tableMenus, 1);
    CHECK_EQ(insertMenus, 0);
    CHECK(state->tableSelActive);
    CHECK_EQ(state->tableRow, 1u);
    CHECK_EQ(state->tableCol, 0u);

    preview.OnContextMenu(wui::Point{100.0f, 300.0f}); // outside the table
    CHECK_EQ(tableMenus, 1);
    CHECK_EQ(insertMenus, 1);
    CHECK(!state->tableSelActive);
}

TEST("preview: table hover no longer draws add/remove helper buttons") {
    InstallServices();
    auto state = MakeState(
        "| 甲 | 乙 |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    preview.OnPointerMove(wui::Point{100.0f, 70.0f}); // hover a body cell
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    const std::string& ops = recorder.Text();
    CHECK(!Contains(ops, "text \"+\""));
    CHECK(!Contains(ops, "text \"−\""));
    CHECK(!Contains(ops, "text \"+   −\""));
}

TEST("preview render: headings, bold runs and tables reach the paint context") {
    InstallServices();
    auto state = MakeState(
        "# 渲染标题\n"
        "\n"
        "正文含 **粗体片段** 与 `代码`。\n"
        "\n"
        "| 甲 | 乙 |\n"
        "| --- | --- |\n"
        "| 丙 | 丁 |\n"
        "\n"
        "$$\n"
        "x^2\n"
        "$$\n");
    state->showWelcome = false;
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 900.0f});

    wui::RecordingPaintContext recorder;
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    preview.ForceLayout(wui::Size{640.0f, 900.0f});
    preview.PaintTree(recorder, palette);

    const std::string& ops = recorder.Text();
    CHECK(recorder.OpCount() > 0);
    CHECK(Contains(ops, "text \"渲染标题\""));
    CHECK(Contains(ops, "粗体片段"));
    CHECK(Contains(ops, "代码"));
    CHECK(Contains(ops, "甲"));
    CHECK(Contains(ops, "丙"));
    CHECK(Contains(ops, "x"));
}

TEST("preview render: italic emphasis passes italic to text draw, reveal hides it") {
    InstallServices();
    auto state = MakeState(
        "**粗体**、*斜体*、***粗斜*** 与 *Latin italic*。\n"
        "\n"
        "| 甲 | 乙 |\n"
        "| --- | --- |\n"
        "| *表斜* | 正文 |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 720.0f, 900.0f});
    preview.ForceLayout(wui::Size{720.0f, 900.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);

    auto paintWithCaret = [&](size_t caret, const std::string& needle,
                              bool wantItalic, bool wantSemiBold) {
        state->caret = caret;
        state->selAnchor = static_cast<size_t>(-1);
        preview.Invalidate(wui::AffectsRender);
        wui::RecordingPaintContext recorder;
        preview.PaintTree(recorder, palette);
        const std::string& ops = recorder.Text();
        size_t pos = 0;
        int matched = 0;
        bool ok = true;
        while ((pos = ops.find("text \"", pos)) != std::string::npos) {
            const size_t lineEnd = ops.find('\n', pos);
            const std::string line = ops.substr(
                pos, lineEnd == std::string::npos ? std::string::npos : lineEnd - pos);
            pos = lineEnd == std::string::npos ? ops.size() : lineEnd + 1;
            if (line.find(needle) == std::string::npos) continue;
            ++matched;
            if ((line.find("italic=1") != std::string::npos) != wantItalic) ok = false;
            const bool semiBold = line.find("weight=2") != std::string::npos;
            if (semiBold != wantSemiBold) ok = false;
        }
        CHECK(matched > 0);
        CHECK(ok);
    };

    // npos caret keeps every construct rendered (nothing revealed).
    const size_t noCaret = static_cast<size_t>(-1);
    paintWithCaret(noCaret, "斜体", true, false);
    // "粗斜" is bold+italic and carries both flags.
    paintWithCaret(noCaret, "粗斜", true, true);
    paintWithCaret(noCaret, "Latin italic", true, false);
    // Plain bold and plain prose never slant.
    paintWithCaret(noCaret, "粗体", false, true);
    // Table cell italic also reaches the painter.
    paintWithCaret(noCaret, "表斜", true, false);

    // Caret inside *斜体* reveals the raw asterisks without slanting them.
    const std::string doc = state->buffer.Slice(0, state->buffer.Size());
    const size_t italicAt = doc.find("*斜体*");
    paintWithCaret(italicAt + 1, "*斜体*", false, false);
}

TEST("preview render: IME composition preview draws single-line in heading and body style") {
    InstallServices();
    auto state = MakeState("# 标题\n\n正文\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);

    auto paintComposition = [&](size_t caret) {
        state->caret = caret;
        state->selAnchor = static_cast<size_t>(-1);
        preview.SetComposition(L"we'r");
        preview.Invalidate(wui::AffectsRender);
        wui::RecordingPaintContext recorder;
        preview.PaintTree(recorder, palette);
        const std::string ops = recorder.Text();
        const std::string needle = "text \"we'r\"";
        const size_t at = ops.find(needle);
        CHECK(at != std::string::npos);
        const size_t lineEnd = ops.find('\n', at);
        const std::string line = ops.substr(
            at, lineEnd == std::string::npos ? std::string::npos : lineEnd - at);
        return std::make_pair(recorder.SingleLineTexts(), line);
    };

    // A wrapping DrawText split "we'r" at the apostrophe and stretched the
    // caret across two rows; the preview must be single-line and take the
    // heading's typography when the caret sits in a heading.
    const auto heading = paintComposition(5); // after "# 标"
    CHECK(heading.first >= 1u);
    CHECK(heading.second.find("size=32") != std::string::npos);
    CHECK(heading.second.find("weight=2") != std::string::npos);

    const auto body = paintComposition(state->buffer.LineStart(2));
    CHECK(body.first >= 1u);
    CHECK(body.second.find("size=16") != std::string::npos);
}

TEST("preview render: non-numeric footnote labels take first-reference order") {
    InstallServices();
    auto state = MakeState(
        "正文引用[^b]和[^a]。\n"
        "\n"
        "[^a]: 脚注甲\n"
        "[^b]: 脚注乙\n");
    state->showWelcome = false;
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    wui::RecordingPaintContext recorder;
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));

    const std::string& ops = recorder.Text();
    // [^b] is referenced first, so it becomes [1]; [^a] becomes [2].
    CHECK(Contains(ops, "text \"[1]\""));
    CHECK(Contains(ops, "text \"[2]\""));
    CHECK(!Contains(ops, "[^a]"));
    CHECK(!Contains(ops, "[^b]"));
    CHECK(Contains(ops, "脚注甲"));
    CHECK(Contains(ops, "脚注乙"));
    // The collected list follows those numbers: [1] before [2].
    CHECK(ops.find("脚注乙") < ops.find("脚注甲"));
}

TEST("preview render: [^2] prints as 2 and its definition follows [^1]") {
    InstallServices();
    auto state = MakeState(
        "正文先引用[^2]再引用[^1]。\n"
        "\n"
        "[^2]: 第二条\n"
        "[^1]: 第一条\n");
    state->showWelcome = false;
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    wui::RecordingPaintContext recorder;
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));

    const std::string& ops = recorder.Text();
    // Numeric labels keep their number; the order in the body is unchanged.
    CHECK(Contains(ops, "text \"[2]\""));
    CHECK(Contains(ops, "text \"[1]\""));
    CHECK(!Contains(ops, "[^2]"));
    CHECK(!Contains(ops, "[^1]"));
    // Both definitions are collected at the end, sorted: 1 before 2.
    CHECK(Contains(ops, "第一条"));
    CHECK(Contains(ops, "第二条"));
    CHECK(ops.find("第一条") < ops.find("第二条"));
    // And they are not painted at their source lines (which sit above).
    CHECK(ops.find("第二条") > ops.find("正文先引用"));
}

TEST("preview render: an image paragraph without a decoder does not crash") {
    InstallServices();
    auto state = MakeState("![截图](missing.png)\n\n后续段落\n");
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.ForceLayout(wui::Size{520.0f, 400.0f});
    wui::RecordingPaintContext recorder;
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    preview.PaintTree(recorder, palette);
    CHECK(recorder.OpCount() > 0);
}

TEST("shell render: the whole window paints into a recording context") {
    RootFixture ui(kSampleDoc);
    ui.state->sidebarOpen = true;
    ui.state->mode = Mode::Split;
    ui.Layout(1000.0f, 700.0f);
    wui::RecordingPaintContext recorder;
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    ui.root->PaintTree(recorder, palette);
    const std::string& ops = recorder.Text();
    CHECK(recorder.OpCount() > 40); // title bar, tabs, sidebar, both editor panes, status bar
    CHECK(Contains(ops, "text \"大纲\""));
    CHECK(Contains(ops, "text \"目录\""));
}

TEST("preview: a short CJK paragraph draws with right-side slack") {
    InstallServices();
    auto state = MakeState("驱动方式"); // no trailing newline, like the reported file
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));

    const std::string& ops = recorder.Text();
    CHECK(Contains(ops, "驱动方式"));
    // DWrite wraps inside the draw rect; a rect exactly as wide as MeasureText
    // reported pushed the last glyph onto a second row ("驱动方" / "式"). The
    // paint rect must carry right-side slack beyond the measured advance.
    const float measured = static_cast<float>(wui::TextSystem::Get()->Measure(
        L"驱动方式", 14.0f, wui::WeightNormal, L"Segoe UI").w);
    float runW = -1.0f;
    const size_t pos = ops.find("text \"驱动方式\"");
    if (pos != std::string::npos) {
        // Skip past the closing quote (Chinese text is multi-byte, so a fixed
        // offset from `text "` would land inside a glyph).
        const size_t quoteEnd = ops.find('"', pos + 6);
        if (quoteEnd != std::string::npos) {
            float x = 0, y = 0, w = 0, h = 0;
            if (std::sscanf(ops.c_str() + quoteEnd + 2, "%f %f %f %f", &x, &y, &w, &h) == 4) runW = w;
        }
    }
    CHECK(runW > 0.0f);
    CHECK(runW >= measured + 4.0f);
}

TEST("workspace: each file keeps its own view mode across save/load") {
    PersistSettings saved;
    saved.mode = Mode::Source; // session-wide fallback, e.g. for an untitled tab
    saved.activeTab = 1;       // the active file is b.md -> instant mode
    saved.tabPaths = {L"C:\\notes\\a.md", L"C:\\notes\\b.md", L"C:\\notes\\c.md"};
    saved.tabModes = {Mode::Source, Mode::Preview, Mode::Split};
    saved.statusMetricsLevel = AppState::kStatusMetricsFull;
    saved.sidebarRoot = L"D:\\docs\\项目";
    saved.fontScale = 1.4f;

    const PersistSettings loaded = DeserializeSettings(SerializeSettings(saved));
    CHECK_EQ(loaded.sidebarRoot, saved.sidebarRoot);
    CHECK_NEAR(loaded.fontScale, 1.4f, 0.001f);
    CHECK_EQ(loaded.tabPaths.size(), loaded.tabModes.size());
    CHECK_EQ(static_cast<int>(loaded.tabModes[0]), static_cast<int>(Mode::Source));
    CHECK_EQ(static_cast<int>(loaded.tabModes[1]), static_cast<int>(Mode::Preview));
    CHECK_EQ(static_cast<int>(loaded.tabModes[2]), static_cast<int>(Mode::Split));
    CHECK_EQ(static_cast<int>(loaded.activeTab), 1);
    CHECK_EQ(loaded.statusMetricsLevel, AppState::kStatusMetricsFull);
    CHECK_EQ(PersistSettings{}.statusMetricsLevel, AppState::kStatusMetricsCharsOnly);

    // Settings written before per-file modes existed fall back to `mode`, and
    // a corrupt mode value is treated as split rather than applied verbatim.
    const PersistSettings legacy = DeserializeSettings(
        "{\"mode\":2,\"tabPaths\":[\"C:/notes/a.md\"],\"activeTab\":0}");
    CHECK(legacy.tabModes.empty());
    CHECK_EQ(static_cast<int>(legacy.mode), static_cast<int>(Mode::Preview));
    CHECK_EQ(legacy.statusMetricsLevel, AppState::kStatusMetricsCharsOnly); // new profile defaults to chars only
    CHECK_EQ(DeserializeSettings("{\"statusMetricsVisible\":true}").statusMetricsLevel,
             AppState::kStatusMetricsFull);
    const PersistSettings legacyHidden =
        DeserializeSettings("{\"statusMetricsVisible\":false}");
    CHECK_EQ(legacyHidden.statusMetricsLevel, AppState::kStatusMetricsCollapsed);
    CHECK_EQ(DeserializeSettings("{\"statusMetricsLevel\":9}").statusMetricsLevel, 2);
    const PersistSettings odd = DeserializeSettings("{\"tabModes\":[0,9,-1]}");
    CHECK_EQ(odd.tabModes.size(), static_cast<size_t>(3));
    CHECK_EQ(static_cast<int>(odd.tabModes[1]), static_cast<int>(Mode::Split));
    CHECK_EQ(static_cast<int>(odd.tabModes[2]), static_cast<int>(Mode::Split));
    CHECK_NEAR(DeserializeSettings("{\"fontScale\":99}").fontScale,
               AppState::kMaxFontScale, 0.001f);
    CHECK_NEAR(DeserializeSettings("{\"fontScale\":-1}").fontScale,
               AppState::kMinFontScale, 0.001f);
}

TEST("state: font zoom rescales rows and clamps") {
    auto state = MakeState("a\n\n# H\n");
    state->ParseBudget(10000, 500.0);
    const float pitch = state->PreviewLinePitch();
    const float total = state->rows.Total();

    CHECK(state->ZoomFont(1.0f));
    CHECK_NEAR(state->fontScale, 1.1f, 0.001f);
    CHECK(state->PreviewLinePitch() > pitch);
    CHECK(state->rows.Total() > total);

    CHECK(state->ZoomFont(-1.0f));
    CHECK_NEAR(state->fontScale, 1.0f, 0.001f);
    CHECK_NEAR(state->rows.Total(), total, 0.01f);

    for (int i = 0; i < 50; ++i) state->ZoomFont(1.0f);
    CHECK_NEAR(state->fontScale, AppState::kMaxFontScale, 0.001f);
    for (int i = 0; i < 50; ++i) state->ZoomFont(-1.0f);
    CHECK_NEAR(state->fontScale, AppState::kMinFontScale, 0.001f);
}

// ===========================================================================
// 5. Regression guards for hand-typed tables and live input
// ===========================================================================

TEST("state: typing a table character by character keeps one table block") {
    auto state = MakeState("");
    const std::string typed =
        "| A | B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n"
        "| 3 | 4 |\n";
    for (const char ch : typed) {
        state->EditAt(state->caret, 0, std::string(1, ch));
        state->ParseBudget(10000, 500.0);
    }
    size_t tables = 0;
    const Block* table = nullptr;
    for (const auto& b : state->doc.blocks) {
        if (b.kind == BlockKind::Table) { ++tables; table = &b; }
    }
    // Without rewinding the parser to the preceding table / pipe line, every
    // new row was left as its own paragraph and the preview came apart.
    CHECK_EQ(tables, static_cast<size_t>(1));
    CHECK(table != nullptr);
    if (!table) return;
    CHECK_EQ(table->lineBegin, static_cast<size_t>(0));
    CHECK_EQ(table->lineEnd, static_cast<size_t>(4));
    const TableData parsed =
        ParseTable(state->buffer.Slice(table->start, table->end - table->start));
    CHECK_EQ(parsed.header.size(), static_cast<size_t>(2));
    CHECK_EQ(parsed.rows.size(), static_cast<size_t>(2));
    CHECK_EQ(parsed.rows[0][0], std::wstring(L"1"));
    CHECK_EQ(parsed.rows[1][1], std::wstring(L"4"));
}

TEST("table: the insert skeleton is a valid editable grid") {
    const std::string md = MakeTableSkeleton(2, 1);
    CHECK(Contains(md, "| --- | --- |"));
    const TableData t = ParseTable(md);
    CHECK_EQ(t.header.size(), static_cast<size_t>(2));
    CHECK_EQ(t.header[0], std::wstring(L"列1"));
    CHECK_EQ(t.header[1], std::wstring(L"列2"));
    CHECK_EQ(t.rows.size(), static_cast<size_t>(1));
    CHECK(t.rows[0].size() == t.header.size());
    for (const auto& cell : t.rows[0]) CHECK(cell.empty());
}

TEST("preview: right-click outside a table asks for the insert menu in instant mode") {
    InstallServices();
    auto state = MakeState(
        "普通文本\n"
        "\n"
        "| A | B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    int inserts = 0;
    int tableMenus = 0;
    preview.OnContextMenuRequest = [&](wui::Point) { ++inserts; };
    preview.OnTableContextMenuRequest = [&](wui::Point) { ++tableMenus; };
    preview.OnContextMenu(wui::Point{70.0f, 18.0f}); // the first paragraph
    CHECK_EQ(inserts, 1);
    CHECK_EQ(tableMenus, 0);
    CHECK_EQ(state->buffer.LineOf(state->caret), static_cast<size_t>(0));
    // A table cell still routes to the table menu, not the insert menu.
    preview.OnContextMenu(wui::Point{160.0f, 90.0f});
    CHECK_EQ(tableMenus, 1);
    CHECK(state->buffer.LineOf(state->caret) >= 2);
}

namespace {

struct PaintText {
    std::string text;
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

std::vector<PaintText> PaintTexts(const std::string& ops) {
    std::vector<PaintText> out;
    size_t pos = 0;
    while ((pos = ops.find("text \"", pos)) != std::string::npos) {
        const size_t quote = ops.find('"', pos + 6);
        if (quote == std::string::npos) break;
        PaintText item;
        item.text = ops.substr(pos + 6, quote - pos - 6);
        if (std::sscanf(ops.c_str() + quote + 2, "%f %f %f %f",
                        &item.x, &item.y, &item.w, &item.h) == 4) {
            out.push_back(std::move(item));
        }
        pos = quote + 1;
    }
    return out;
}

struct PaintRect {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

PaintRect PaintedCaret(const std::string& ops) {
    size_t pos = 0;
    while ((pos = ops.find("fill ", pos)) != std::string::npos) {
        PaintRect r;
        if (std::sscanf(ops.c_str() + pos + 5, "%f %f %f %f",
                        &r.x, &r.y, &r.w, &r.h) == 4 &&
            std::fabs(r.w - 1.5f) < 0.01f) {
            return r;
        }
        pos += 5;
    }
    return {-100000.0f, -100000.0f, 0.0f, 0.0f};
}

float PaintedCaretY(const std::string& ops) {
    return PaintedCaret(ops).y;
}

} // namespace

TEST("preview: the caret sits on the wrapped line inside a table cell") {
    InstallServices();
    auto state = MakeState(
        "| H1 | H2 |\n"
        "| --- | --- |\n"
        "| one two three four five six seven eight nine ten | z |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 320.0f, 600.0f});
    preview.ForceLayout(wui::Size{320.0f, 600.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext warm;
    preview.PaintTree(warm, palette);

    // The long cell wraps into several painted runs. Pick the first two.
    std::vector<PaintText> cellLines;
    for (const auto& item : PaintTexts(warm.Text())) {
        if (item.text.find("one") != std::string::npos ||
            item.text.find("two") != std::string::npos ||
            item.text.find("three") != std::string::npos ||
            item.text.find("four") != std::string::npos ||
            item.text.find("five") != std::string::npos ||
            item.text.find("six") != std::string::npos ||
            item.text.find("seven") != std::string::npos ||
            item.text.find("eight") != std::string::npos ||
            item.text.find("nine") != std::string::npos ||
            item.text.find("ten") != std::string::npos) {
            cellLines.push_back(item);
        }
    }
    CHECK(cellLines.size() >= 2);
    if (cellLines.size() < 2) return;
    std::sort(cellLines.begin(), cellLines.end(),
              [](const PaintText& a, const PaintText& b) { return a.y < b.y; });
    // Cell text is now laid out word by word, so several items can share one
    // visual row. Keep one representative per distinct y to pick two wrapped rows.
    std::vector<PaintText> rows;
    for (const auto& item : cellLines) {
        if (rows.empty() || std::fabs(item.y - rows.back().y) > 1.0f) {
            rows.push_back(item);
        }
    }
    CHECK(rows.size() >= 2);
    if (rows.size() < 2) return;
    cellLines = rows;

    preview.OnPointerDown(wui::Point{cellLines[0].x + 3.0f, cellLines[0].y + 6.0f});
    const size_t firstCaret = state->caret;
    wui::RecordingPaintContext firstPaint;
    preview.PaintTree(firstPaint, palette);
    const PaintRect firstBox = PaintedCaret(firstPaint.Text());
    const float firstY = firstBox.y;

    preview.OnPointerDown(wui::Point{cellLines[1].x + 3.0f, cellLines[1].y + 6.0f});
    const size_t secondCaret = state->caret;
    wui::RecordingPaintContext secondPaint;
    preview.PaintTree(secondPaint, palette);
    const PaintRect secondBox = PaintedCaret(secondPaint.Text());
    const float secondY = secondBox.y;

    CHECK(secondCaret > firstCaret); // the click maps into the later wrapped text
    CHECK(firstY > -100000.0f);
    CHECK(secondY > -100000.0f);
    CHECK(secondY > firstY + 15.0f); // ...and the caret moved down a visual row
    // Table glyphs are kTableCellSize DIP; the caret matches them.
    CHECK_NEAR(firstBox.h, 16.0f, 0.25f);
    CHECK_NEAR(secondBox.h, 16.0f, 0.25f);
}

TEST("preview: every painted table opens the table context menu") {
    InstallServices();
    auto state = MakeState(
        "| H1 | H2 |\n"
        "| --- | --- |\n"
        "| one | two |\n"
        "\n"
        "## 边界\n"
        "\n"
        "| K1 | K2 |\n"
        "| --- | --- |\n"
        "| three | four |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 600.0f, 600.0f});
    preview.ForceLayout(wui::Size{600.0f, 600.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext warm;
    preview.PaintTree(warm, palette);

    std::vector<size_t> tableBlocks;
    for (size_t i = 0; i < state->doc.blocks.size(); ++i) {
        if (state->doc.blocks[i].kind == BlockKind::Table) tableBlocks.push_back(i);
    }
    CHECK_EQ(tableBlocks.size(), 2u);
    if (tableBlocks.size() < 2) return;

    const auto texts = PaintTexts(warm.Text());
    const PaintText* firstHeader = nullptr;
    const PaintText* secondHeader = nullptr;
    for (const auto& item : texts) {
        if (item.text == "H1") firstHeader = &item;
        if (item.text == "K1") secondHeader = &item;
    }
    CHECK(firstHeader != nullptr);
    CHECK(secondHeader != nullptr);
    if (!firstHeader || !secondHeader) return;

    int tableMenus = 0;
    int insertMenus = 0;
    size_t menuBlock = static_cast<size_t>(-1);
    preview.OnTableContextMenuRequest = [&](wui::Point) {
        ++tableMenus;
        menuBlock = state->tableBlock;
    };
    preview.OnContextMenuRequest = [&](wui::Point) { ++insertMenus; };

    preview.OnContextMenu(wui::Point{firstHeader->x + 3.0f, firstHeader->y + 6.0f});
    CHECK_EQ(tableMenus, 1);
    CHECK_EQ(insertMenus, 0);
    CHECK_EQ(menuBlock, tableBlocks[0]);

    preview.OnContextMenu(wui::Point{secondHeader->x + 3.0f, secondHeader->y + 6.0f});
    CHECK_EQ(tableMenus, 2);
    CHECK_EQ(insertMenus, 0);
    CHECK_EQ(menuBlock, tableBlocks[1]);
}

TEST("fuzz: random live input keeps the caret and document in step") {
    InstallServices();
    static const wchar_t kAlphabet[] = {L'a', L'b', L' ', L'|', L'-', L'中', L'x'};
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    for (int mode = 0; mode < 2; ++mode) {
        auto state = MakeState("# 标题\n\n普通段落\n");
        state->mode = mode == 0 ? Mode::Preview : Mode::Split;
        state->showWelcome = false;
        PreviewWidget preview(state);
        preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
        preview.ForceLayout(wui::Size{420.0f, 600.0f});
        preview.SetFocused(true);
        {
            wui::RecordingPaintContext warm;
            preview.PaintTree(warm, palette);
        }
        std::mt19937 rng(20261216u + static_cast<unsigned>(mode));
        for (int step = 0; step < 120; ++step) {
            const size_t before = state->caret;
            const std::string beforeText = state->buffer.Slice(0, state->buffer.Size());
            const int pick = static_cast<int>(rng() % 12);
            if (pick < 6) {
                const wchar_t ch = kAlphabet[rng() % (sizeof(kAlphabet) / sizeof(kAlphabet[0]))];
                const std::string utf8 = wui::WideToUtf8(std::wstring(1, ch));
                CHECK(preview.OnChar(ch));
                CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()),
                         beforeText.substr(0, before) + utf8 + beforeText.substr(before));
                CHECK_EQ(state->caret, before + utf8.size());
            } else if (pick == 6) {
                // Enter continues a non-empty bullet item and turns an empty
                // one into a blank paragraph (Typora-style list editing).
                const size_t line = state->buffer.LineOf(before);
                const size_t ls = state->buffer.LineStart(line);
                const size_t le = state->buffer.LineEnd(line);
                const std::string lineText = state->buffer.Line(line);
                const size_t ind = lineText.find_first_not_of(' ');
                const bool bullet = ind != std::string::npos &&
                    lineText.compare(ind, 2, "- ") == 0 && before >= ls + ind + 2;
                std::string expected;
                size_t expectedCaret = before + 1;
                if (bullet && lineText.find_first_not_of(" \t", ind + 2) == std::string::npos) {
                    expected = beforeText.substr(0, ls) + beforeText.substr(le);
                    expectedCaret = ls;
                } else if (bullet) {
                    expected = beforeText.substr(0, before) + "\n" +
                               lineText.substr(0, ind) + "- " + beforeText.substr(before);
                    expectedCaret = before + 1 + ind + 2;
                } else {
                    expected = beforeText.substr(0, before) + "\n" + beforeText.substr(before);
                }
                CHECK(preview.OnKeyDown(wui::KeyReturn, 0));
                CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), expected);
                CHECK_EQ(state->caret, expectedCaret);
            } else if (pick == 7 && before > 0) {
                const size_t line = state->buffer.LineOf(before);
                const size_t ls = state->buffer.LineStart(line);
                const std::string lineText = state->buffer.Line(line);
                const size_t ind = lineText.find_first_not_of(' ');
                const bool atMarkerEnd = ind != std::string::npos &&
                    lineText.compare(ind, 2, "- ") == 0 && before == ls + ind + 2;
                const std::string prevLine = line > 0 ? state->buffer.Line(line - 1) : std::string();
                const size_t prevInd = prevLine.find_first_not_of(' ');
                const bool prevBullet = prevInd != std::string::npos &&
                    prevLine.compare(prevInd, 2, "- ") == 0;
                if (atMarkerEnd) {
                    std::string replacement = lineText.substr(0, ind);
                    if (lineText.find_first_not_of(" \t", ind + 2) == std::string::npos &&
                        prevBullet && prevInd <= ind) {
                        replacement.assign(prevInd + 2, ' ');
                    }
                    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
                    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()),
                             beforeText.substr(0, ls) + replacement + beforeText.substr(before));
                    CHECK_EQ(state->caret, ls + replacement.size());
                } else if (line > 0 && !lineText.empty() &&
                           lineText.find_first_not_of(" \t") == std::string::npos &&
                           (prevBullet || (state->doc.BlockForLine(line - 1) &&
                                           state->doc.BlockForLine(line - 1)->listCol > 0))) {
                    // Empty indented paragraph under a list item: one
                    // Backspace removes the whole line and rejoins the item.
                    const size_t le = state->buffer.LineEnd(line);
                    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
                    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()),
                             beforeText.substr(0, ls - 1) + beforeText.substr(le));
                    CHECK_EQ(state->caret, ls - 1);
                } else {
                    const size_t prev = state->buffer.PrevCodePoint(before);
                    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
                    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()),
                             beforeText.substr(0, prev) + beforeText.substr(before));
                }
            } else {
                // Navigation never rewrites the document; it only moves the caret.
                static const int kKeys[] = {wui::KeyLeft, wui::KeyRight,
                                            wui::KeyUp, wui::KeyDown};
                preview.OnKeyDown(kKeys[rng() % 4], 0);
                CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), beforeText);
            }
            CHECK(state->caret <= state->buffer.Size());
            CHECK(state->buffer.LineOf(state->caret) < state->buffer.LineCount());

            // Every frame the host parses a budget then paints. Keep the caret
            // visible and make sure its painted geometry stays finite.
            state->ParseBudget(10000, 500.0);
            preview.RevealLine(std::min(state->buffer.LineOf(state->caret),
                                        state->rows.Count() - 1));
            wui::RecordingPaintContext frame;
            preview.PaintTree(frame, palette);
            const std::string ops = frame.Text();
            const size_t caret = ops.find("fill ");
            CHECK(caret != std::string::npos);
            float x = 0, y = 0, w = 0, h = 0;
            if (caret != std::string::npos) {
                std::sscanf(ops.c_str() + caret + 5, "%f %f %f %f", &x, &y, &w, &h);
                CHECK(std::isfinite(x) && std::isfinite(y));
            }
        }
    }
}

TEST("state: Enter above a table does not leave a giant blank line") {
    InstallServices();
    auto state = MakeState(
        "#可能\n"
        "\n"
        "\n"
        "| 甲 | 乙 |\n"
        "| --- | --- |\n");
    state->mode = Mode::Split;
    CHECK(state->rows.Get(3) > 40.0f); // the table header owns a tall row

    // Pressing Enter at the end of the heading shifts the old lines (including
    // the table) down. Row heights are indexed by line, so without a reset the
    // blank line at row 3 inherits the table's height and the preview shows a
    // huge empty band above the table (JmarkSample.md, after "#可能").
    state->EditAt(state->buffer.LineEnd(0), 0, "\n");
    state->ParseBudget(10000, 500.0);
    // Blank lines in a pending soft-break run (blank below) use one line pitch,
    // while the blank line directly above the table keeps its full row height.
    CHECK_NEAR(state->rows.Get(1), AppState::kPreviewLinePitch, 1.0f);
    CHECK_NEAR(state->rows.Get(2), AppState::kPreviewLinePitch, 1.0f);
    CHECK_NEAR(state->rows.Get(3), AppState::kPreviewRowHeight, 1.0f);
    CHECK(state->rows.Get(4) > 40.0f); // the table header moved here
}

TEST("table: a grid without a leading pipe keeps every cell") {
    const TableData t = ParseTable("1|2|\n|--|--|\n|||\n");
    CHECK_EQ(t.header.size(), static_cast<size_t>(2));
    CHECK_EQ(t.header[0], std::wstring(L"1"));
    CHECK_EQ(t.header[1], std::wstring(L"2"));
    CHECK_EQ(t.rows.size(), static_cast<size_t>(1));
    CHECK_EQ(t.rows[0].size(), static_cast<size_t>(2));
    // The ordinary | a | b | form must not gain an empty first cell.
    const TableData bordered = ParseTable("| a | b |\n| --- | --- |\n| c | d |\n");
    CHECK_EQ(bordered.header.size(), static_cast<size_t>(2));
    CHECK_EQ(bordered.header[0], std::wstring(L"a"));
    CHECK_EQ(bordered.rows[0][1], std::wstring(L"d"));
}

TEST("preview: table header follows the delimiter alignment") {
    InstallServices();
    // GFM applies the delimiter row's alignment to header cells too:
    // `---` / `:---` left, `:---:` centre, `---:` right. Alignment is folded
    // into each painted word's x position; compare the header word's x against
    // the cell's left edge and right edge to verify all three alignments.
    const auto headerX = [](const std::string& delim) -> float {
        auto state = MakeState("| 甲乙丙丁 |\n| " + delim + " |\n| 1 |\n");
        state->mode = Mode::Preview;
        state->showWelcome = false;
        PreviewWidget preview(state);
        preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
        preview.ForceLayout(wui::Size{640.0f, 700.0f});
        wui::RecordingPaintContext paint;
        preview.PaintTree(paint, MakeThemePalette(kDefaultTheme));
        // Adjacent same-style CJK words coalesce into one painted run; the run
        // containing 甲 starts at the left edge of the header inside the column.
        float x = -1.0f;
        for (const auto& item : PaintTexts(paint.Text())) {
            if (item.text.find("\xE7\x94\xB2") != std::string::npos) {
                if (x < 0.0f || item.x < x) x = item.x;
            }
        }
        return x;
    };
    const float left = headerX("---");
    const float left2 = headerX(":---");
    const float center = headerX(":---:");
    const float right = headerX("---:");
    CHECK(left > 0.0f);
    CHECK_NEAR(left, left2, 0.5f);
    // Left-aligned hugs the left edge, right-aligned hugs the right edge, and
    // centred sits roughly halfway between them.
    CHECK(center > left + 10.0f);
    CHECK(right > center + 10.0f);
    CHECK_NEAR(center - left, right - center, 2.0f);
}

TEST("preview: a pipe table without spaces paints all of its cells") {
    InstallServices();
    auto state = MakeState("1|2|\n|--|--|\n|||\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    wui::RecordingPaintContext paint;
    preview.PaintTree(paint, MakeThemePalette(kDefaultTheme));
    const std::string ops = paint.Text();
    // Both header cells and the bordered variant must be present as draw ops.
    CHECK(ops.find("\"1\"") != std::string::npos);
    CHECK(ops.find("\"2\"") != std::string::npos);
    CHECK(ops.find("size=16.00 weight=2") != std::string::npos);
}

TEST("preview: caret on a header-only table sits in a cell, not over the header") {
    InstallServices();
    auto state = MakeState("|12|34|\n|--|--|\n");
    state->mode = Mode::Split;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 900.0f, 700.0f});
    preview.ForceLayout(wui::Size{900.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, palette);
    }
    // Typing `| -- | -- |` leaves the caret on the delimiter line. A header-only
    // table paints one row; the caret must land in the last header cell rather
    // than being drawn at the document's left margin over the header text.
    state->caret = state->buffer.LineEnd(1);
    wui::RecordingPaintContext paint;
    preview.PaintTree(paint, palette);
    float cx = -1.0f, cy = -1.0f;
    const std::string ops = paint.Text();
    size_t pos = 0;
    while ((pos = ops.find("fill ", pos)) != std::string::npos) {
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(ops.c_str() + pos + 5, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
            std::fabs(w - 1.5f) < 0.01f) {
            cx = x; cy = y;
            break;
        }
        pos += 5;
    }
    CHECK(cx > 400.0f); // the last header cell, not the left margin (old: ~144)
    CHECK(cy > 0.0f && cy < 100.0f);
}


TEST("preview: clicking right of a line puts the caret at that line's end") {
    InstallServices();
    // Each line is one block; the inline parser consumes image/math/bold markup,
    // and the block's byte span ends with its newline. Clicking in the blank area
    // to the right must stay on the clicked line's end in both preview modes.
    const std::string doc =
        "# 标题一\n"
        "普通一行文字\n"
        "![图](missing.png)\n"
        "$x=1$\n"
        "包含公式 $x=1$ 的行\n"
        "**粗体** 文本\n"
        "- 列表项\n"
        "> 引用行\n"
        "行尾是数学 $y=2$\n"
        "plain english line\n";
    for (int pass = 0; pass < 2; ++pass) {
        auto state = MakeState(doc);
        state->mode = pass == 0 ? Mode::Preview : Mode::Split;
        state->showWelcome = false;
        PreviewWidget preview(state);
        preview.Arrange(wui::Rect{0.0f, 0.0f, 900.0f, 900.0f});
        preview.ForceLayout(wui::Size{900.0f, 900.0f});
        {
            wui::RecordingPaintContext warm;
            preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
        }
        // Painted text column for a 900 DIP wide widget: available = 890.
        // Preview centres an 820 column and pads 18 on each side; split pads 18.
        const float textLeft = pass == 0 ? 53.0f : 18.0f;
        const float textRight = pass == 0 ? 837.0f : 872.0f;
        for (size_t line = 0; line + 1 < state->buffer.LineCount(); ++line) {
            const float y = 10.0f + state->rows.Prefix(line) + 6.0f;
            state->caret = 0;
            // 8 DIP from the painted right edge: inside the column in both modes
            // (the instant column's old TextWidth clamp stopped 26 DIP short).
            preview.OnPointerDown(wui::Point{textRight - 8.0f, y});
            CHECK_EQ(state->caret, state->buffer.LineEnd(line));
            CHECK_EQ(state->buffer.LineOf(state->caret), line);
        }
        (void)textLeft;
    }
}

TEST("preview: a wrapped line's right blank maps to its own visual row") {
    InstallServices();
    std::string line;
    for (int i = 0; i < 40; ++i) line += "word" + std::to_string(i) + " ";
    auto state = MakeState(line + "\nnext line\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 700.0f});
    preview.ForceLayout(wui::Size{420.0f, 700.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    // available = 410; column = min(820, 410 - 64) = 346; left = (410-346)/2 + 18.
    const float textLeft = (410.0f - 346.0f) * 0.5f + 18.0f;
    const float textWidth = 346.0f - 36.0f;
    const float top = 10.0f;
    const float height = state->rows.Get(0);
    const float pitch = state->PreviewLinePitch();
    // The first line is a soft-break paragraph adjacent to "next line", so its
    // block carries no trailing gap: height is a whole number of pitches.
    const int rows = static_cast<int>(height / pitch + 0.5f);
    CHECK(rows >= 2);
    const size_t lineEnd = state->buffer.LineEnd(0);
    size_t previous = 0;
    for (int r = 0; r < rows; ++r) {
        state->caret = 0;
        preview.OnPointerDown(wui::Point{textLeft + textWidth - 8.0f,
                                         top + pitch * static_cast<float>(r) + pitch * 0.5f});
        CHECK_EQ(state->buffer.LineOf(state->caret), static_cast<size_t>(0));
        CHECK(state->caret > previous); // every visual row advances through the line
        previous = state->caret;
    }
    // Right blank of the last visual row reaches the source line end, never the
    // next line's start (the trailing newline used to act as a phantom last word).
    CHECK_EQ(previous, lineEnd);
    // A click near the bottom of the last visual row still belongs to it.
    state->caret = 0;
    preview.OnPointerDown(wui::Point{textLeft + textWidth - 8.0f,
                                     top + pitch * static_cast<float>(rows - 1) + pitch - 4.0f});
    CHECK_EQ(state->buffer.LineOf(state->caret), static_cast<size_t>(0));
    CHECK_EQ(state->caret, lineEnd);
    // The next source line is a soft break with no paragraph gap, so just past
    // the last visual row already lands on line 1.
    state->caret = 0;
    preview.OnPointerDown(wui::Point{textLeft + textWidth - 8.0f,
                                     top + pitch * static_cast<float>(rows) + 3.0f});
    CHECK_EQ(state->buffer.LineOf(state->caret), static_cast<size_t>(1));
}

TEST("preview: typing a closing ~~ or == paints the parsed line on the first frame") {
    InstallServices();
    for (const std::string marker : {std::string("~~"), std::string("==")}) {
        // Start with one closing marker already typed; the next keystroke closes
        // the span, so the inline parser drops the markers from the rendered text.
        auto state = MakeState(marker + "abc" + marker.substr(0, 1) + "\n");
        state->mode = Mode::Preview;
        state->showWelcome = false;
        PreviewWidget preview(state);
        preview.Arrange(wui::Rect{0.0f, 0.0f, 600.0f, 400.0f});
        preview.ForceLayout(wui::Size{600.0f, 400.0f});
        preview.SetFocused(true);
        state->caret = state->buffer.LineEnd(0);
        {
            wui::RecordingPaintContext warm;
            preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
        }
        const float beforeHeight = state->rows.Get(0);
        preview.OnChar(static_cast<wchar_t>(marker[0]));
        // Paint immediately, before any timer frame could run ParseBudget: the
        // edited line used to have no Block yet and was painted once as raw text
        // (markers visible), then reflowed to the styled run on the next frame.
        wui::RecordingPaintContext paint;
        preview.PaintTree(paint, MakeThemePalette(kDefaultTheme));
        const std::string& ops = paint.Text();
        CHECK(ops.find("text \"" + marker) == std::string::npos);
        CHECK(ops.find("text \"abc\"") != std::string::npos);
        CHECK_NEAR(state->rows.Get(0), beforeHeight, 0.5f);
    }
}

TEST("preview: typing in the split source pane parses before the preview paints") {
    InstallServices();
    auto state = MakeState("~~abc~\n");
    state->mode = Mode::Split;
    state->showWelcome = false;
    SourceEditorWidget source(state);
    PreviewWidget preview(state);
    source.Arrange(wui::Rect{0.0f, 0.0f, 400.0f, 400.0f});
    source.ForceLayout(wui::Size{400.0f, 400.0f});
    preview.Arrange(wui::Rect{400.0f, 0.0f, 500.0f, 400.0f});
    preview.ForceLayout(wui::Size{500.0f, 400.0f});
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    state->caret = state->buffer.LineEnd(0);
    source.OnChar(L'~');
    // No ParseBudget call here: the edit itself has to leave the block parsed so
    // the right-hand preview paints the styled text on its very next frame.
    wui::RecordingPaintContext paint;
    preview.PaintTree(paint, MakeThemePalette(kDefaultTheme));
    const std::string& ops = paint.Text();
    CHECK(ops.find("text \"~~") == std::string::npos);
    CHECK(ops.find("text \"abc\"") != std::string::npos);
}

TEST("syntax help card: aligned rows paint and mouse selection copies the selected text") {
    InstallServices();
    HelpLayer help(HelpLayer::Page::Syntax);
    help.SetBounds(wui::Rect{0.0f, 0.0f, 1000.0f, 700.0f});
    CHECK(help.Active());

    wui::RecordingPaintContext recorder;
    help.Paint(recorder, MakeThemePalette(kDefaultTheme));
    const std::string& ops = recorder.Text();
    CHECK(Contains(ops, "Markdown 输入语法"));
    CHECK(Contains(ops, "复制所选"));
    CHECK(Contains(ops, "标题"));
    CHECK(Contains(ops, "# 一级"));
    CHECK(Contains(ops, "**粗体**"));
    CHECK(Contains(ops, "```mermaid"));
    CHECK(Contains(ops, "flowchart TD"));
    CHECK(Contains(ops, "关闭"));

    // Card is 660x642 centred in 1000x700: x 170..830, y 29..671.
    // First body line sits at x=298, y=115..133 (mono, 18 high).
    // Dragging across the first line selects exactly that line's text.
    help.OnPointerDown(wui::Point{298.0f, 124.0f});
    help.OnPointerMove(wui::Point{820.0f, 124.0f});
    help.OnPointerUp(wui::Point{820.0f, 124.0f});
    const std::wstring firstLine = help.SelectedText();
    CHECK(firstLine == L"# 一级    ## 二级    ### 三级（最多六级）");

    // Ctrl+C copies only the selection, never the whole page.
    g_fakeClipboard.Clear();
    CHECK(help.OnKeyDown('C', wui::ModCtrl));
    CHECK(g_fakeClipboard.GetText() == firstLine);
    CHECK(g_fakeClipboard.GetText().find(L"Markdown 输入语法") == std::wstring::npos);

    // Dragging onto the next visual line includes the line break.
    help.OnPointerDown(wui::Point{298.0f, 124.0f});
    help.OnPointerMove(wui::Point{820.0f, 142.0f});
    help.OnPointerUp(wui::Point{820.0f, 142.0f});
    const std::wstring twoLines = help.SelectedText();
    CHECK(twoLines.find(L"# 一级") == 0);
    CHECK(twoLines.find(L"\n**粗体**") != std::wstring::npos);

    // The 复制所选 button (centre 652,635) copies the current selection.
    g_fakeClipboard.Clear();
    help.OnPointerDown(wui::Point{652.0f, 635.0f});
    help.OnPointerUp(wui::Point{652.0f, 635.0f});
    CHECK(g_fakeClipboard.GetText() == twoLines);

    // With no selection Ctrl+C copies nothing (no whole-page copy fallback).
    help.OnPointerDown(wui::Point{300.0f, 60.0f});
    help.OnPointerUp(wui::Point{300.0f, 60.0f});
    CHECK(help.SelectedText().empty());
    g_fakeClipboard.Clear();
    CHECK(help.OnKeyDown('C', wui::ModCtrl));
    CHECK(g_fakeClipboard.GetText().empty());

    // Ctrl+A selects every body line; Ctrl+C then copies the whole reference body.
    CHECK(help.OnKeyDown('A', wui::ModCtrl));
    g_fakeClipboard.Clear();
    CHECK(help.OnKeyDown('C', wui::ModCtrl));
    const std::wstring all = g_fakeClipboard.GetText();
    CHECK(all.find(L"# 一级") != std::wstring::npos);
    CHECK(all.find(L"**粗体**") != std::wstring::npos);
    CHECK(all.find(L"```mermaid") != std::wstring::npos);
    CHECK(all.find(L"右键可插入") != std::wstring::npos);

    // Escape closes the card.
    CHECK(help.OnKeyDown(VK_ESCAPE, 0));
    CHECK(!help.Active());
}

TEST("shortcuts help card: aligned rows, selection and copy button") {
    InstallServices();
    HelpLayer help(HelpLayer::Page::Shortcuts);
    help.SetBounds(wui::Rect{0.0f, 0.0f, 1000.0f, 700.0f});
    CHECK(help.Active());

    wui::RecordingPaintContext recorder;
    help.Paint(recorder, MakeThemePalette(kDefaultTheme));
    // Derive geometry from the recorded paint ops: the card grows with content,
    // so hardcoded coordinates would be stale whenever the shortcut list changes.
    const std::string& ops = recorder.Text();
    CHECK(Contains(ops, "Jmark 快捷键"));
    CHECK(Contains(ops, "复制所选"));
    CHECK(Contains(ops, "文件"));
    CHECK(Contains(ops, "编辑"));
    CHECK(Contains(ops, "视图"));
    CHECK(Contains(ops, "其他"));
    CHECK(Contains(ops, "Ctrl+N"));
    CHECK(Contains(ops, "Ctrl+Shift+S"));
    CHECK(Contains(ops, "关闭"));

    const auto rectOf = [&](const std::string& needle, size_t from = 0) -> wui::Rect {
        const size_t at = ops.find("text \"" + needle + "\" ", from);
        if (at == std::string::npos) return {};
        float x = 0, y = 0, w = 0, h = 0;
        CHECK(sscanf(ops.c_str() + at + needle.size() + 8, "%f %f %f %f", &x, &y, &w, &h) == 4);
        return {x, y, w, h};
    };
    const std::wstring firstLine = L"新建 Ctrl+N    打开 Ctrl+O    保存 Ctrl+S    另存为 Ctrl+Shift+S";
    const wui::Rect firstRect = rectOf("新建 Ctrl+N    打开 Ctrl+O    保存 Ctrl+S    另存为 Ctrl+Shift+S");
    const wui::Rect copyRect = rectOf("复制所选");
    const wui::Rect closeRect = rectOf("关闭");
    const wui::Point copyAt{copyRect.x + copyRect.w * 0.5f, copyRect.y + copyRect.h * 0.5f};
    const wui::Point closeAt{closeRect.x + closeRect.w * 0.5f, closeRect.y + closeRect.h * 0.5f};

    // No selection: Ctrl+C and the copy button do not copy anything.
    g_fakeClipboard.Clear();
    CHECK(help.OnKeyDown('C', wui::ModCtrl));
    CHECK(g_fakeClipboard.GetText().empty());
    help.OnPointerDown(copyAt);
    help.OnPointerUp(copyAt);
    CHECK(g_fakeClipboard.GetText().empty());

    // Drag-select the first line, then copy through the button.
    help.OnPointerDown(wui::Point{firstRect.x, firstRect.y + firstRect.h * 0.5f});
    help.OnPointerMove(wui::Point{firstRect.x + firstRect.w, firstRect.y + firstRect.h * 0.5f});
    help.OnPointerUp(wui::Point{firstRect.x + firstRect.w, firstRect.y + firstRect.h * 0.5f});
    CHECK(help.SelectedText() == firstLine);

    g_fakeClipboard.Clear();
    help.OnPointerDown(copyAt);
    help.OnPointerUp(copyAt);
    CHECK(g_fakeClipboard.GetText() == firstLine);
    CHECK(g_fakeClipboard.GetText().find(L"Jmark 快捷键") == std::wstring::npos);

    // 关闭 button dismisses the card.
    help.OnPointerDown(closeAt);
    help.OnPointerUp(closeAt);
    CHECK(!help.Active());
}

TEST("status bar: far bottom-right chip cycles three metrics states") {
    InstallServices();
    auto state = MakeState("正文\n");
    state->menuExpanded = false;
    state->mode = Mode::Preview;
    state->statusMetricsLevel = AppState::kStatusMetricsFull;
    StatusBarWidget bar(state);
    bar.Arrange(wui::Rect{0.0f, 758.0f, 1000.0f, 42.0f});
    const auto paint = [&]() {
        wui::RecordingPaintContext recorder;
        bar.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
        return recorder.Text();
    };
    const auto statusText = [](const std::string& ops) {
        const size_t marker = ops.find(" 字符");
        CHECK(marker != std::string::npos);
        const size_t begin = ops.rfind("text \"", marker);
        CHECK(begin != std::string::npos);
        const size_t end = ops.find('"', begin + 6);
        CHECK(end != std::string::npos);
        return ops.substr(begin + 6, end - (begin + 6));
    };

    const std::string before = paint();
    const std::string beforeText = statusText(before);
    const size_t beforeLen = beforeText.size();
    const wui::Rect chipFixed = bar.ModeChipRect();
    CHECK_NEAR(chipFixed.x, 944.0f, 0.5f);
    CHECK_NEAR(chipFixed.Right(), 990.0f, 0.5f);
    CHECK_NEAR(chipFixed.y, 768.0f, 0.5f);
    // Line 1 and column 1 are shown plainly; the slot keeps its width with
    // figure spaces, not with "0001".
    CHECK(beforeText.find("0001") == std::string::npos);
    CHECK(Contains(beforeText, "帧"));

    // Typing changes several counters; none of them may resize the strip or
    // move the bottom-right mode chip.
    state->EditAt(state->buffer.LineEnd(0), 0, "更多文字");
    const std::string after = paint();
    CHECK_EQ(statusText(after).size(), beforeLen);
    CHECK_NEAR(bar.ModeChipRect().x, chipFixed.x, 0.5f);

    // Clicking the chip cycles: full -> characters only -> collapsed -> full.
    int toggles = 0;
    bar.OnStatusToggle = [&]() { ++toggles; };
    const auto clickChip = [&]() {
        const wui::Rect chip = bar.ModeChipRect();
        bar.OnPointerDown(wui::Point{chip.x + chip.w * 0.5f, chip.y + chip.h * 0.5f});
        bar.OnPointerUp(wui::Point{chip.x + chip.w * 0.5f, chip.y + chip.h * 0.5f});
    };
    clickChip();
    CHECK_EQ(state->statusMetricsLevel, AppState::kStatusMetricsCharsOnly);
    CHECK_EQ(toggles, 1);
    const std::string charsOnly = paint();
    CHECK(statusText(charsOnly).size() < beforeLen);
    CHECK(Contains(statusText(charsOnly), "行"));
    CHECK(statusText(charsOnly).find("帧") == std::string::npos);
    CHECK(statusText(charsOnly).find("块") == std::string::npos);
    CHECK(Contains(charsOnly, "预览"));
    CHECK_NEAR(bar.ModeChipRect().x, chipFixed.x, 0.5f);

    clickChip();
    CHECK_EQ(state->statusMetricsLevel, AppState::kStatusMetricsCollapsed);
    CHECK_EQ(toggles, 2);
    const std::string folded = paint();
    CHECK(folded.find(" 字符") == std::string::npos);
    CHECK(Contains(folded, "预览"));
    CHECK_NEAR(bar.ModeChipRect().x, chipFixed.x, 0.5f);

    clickChip();
    CHECK_EQ(state->statusMetricsLevel, AppState::kStatusMetricsFull);
    CHECK_EQ(toggles, 3);
    CHECK_EQ(statusText(paint()).size(), beforeLen);
    CHECK_NEAR(bar.ModeChipRect().x, chipFixed.x, 0.5f);

    state->menuExpanded = true;
    paint();
    CHECK_NEAR(bar.ModeChipRect().x, chipFixed.x, 0.5f);
    clickChip();
    CHECK_EQ(state->statusMetricsLevel, AppState::kStatusMetricsCharsOnly);
    CHECK_NEAR(bar.ModeChipRect().x, chipFixed.x, 0.5f);

    // Document zoom never enlarges the 源码/预览 chip or the status chrome.
    state->fontScale = 1.6f;
    CHECK_NEAR(bar.ModeChipRect().x, chipFixed.x, 0.5f);
    CHECK_NEAR(bar.ModeChipRect().w, chipFixed.w, 0.5f);
    const std::string zoomed = paint();
    CHECK(Contains(zoomed, "text \"预览\""));
    CHECK(Contains(zoomed, "size=11.5"));
    CHECK(zoomed.find("size=18.4") == std::string::npos);
}

TEST("preview: typing on a fresh empty line does not shift the rows below") {
    InstallServices();
    auto state = MakeState("第一行\n第二行\n");
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    const auto paintFrame = [&]() {
        wui::RecordingPaintContext frame;
        preview.PaintTree(frame, MakeThemePalette(kDefaultTheme));
    };

    // Enter in the middle of the document inserts a blank line right before the
    // next paragraph. Its row has no block, but typing a character there makes
    // it a paragraph adjacent to that next line and drops its trailing gap, so
    // the blank line must already have one line pitch. Otherwise the caret's
    // row shrinks by RowGap and every row below jumps up on the first keystroke.
    state->EditAt(state->buffer.LineEnd(0), 0, "\n");
    state->ParseBudget(10000, 500.0);
    state->caret = state->buffer.LineStart(1);
    paintFrame();
    const float blankH = state->rows.Get(1);
    const float blankBelowTop = state->rows.Prefix(2);
    const auto blankCaret = preview.ImeCaret();
    CHECK_NEAR(blankH, state->PreviewLinePitch(), 0.5f);

    // Typing the first character turns the blank line into a paragraph block
    // that is adjacent to the following line, so its trailing paragraph gap is
    // omitted and the row settles to one line pitch. The parser/measurement must
    // agree on that height, otherwise every row below shifts on a keystroke.
    state->EditAt(state->buffer.LineStart(1), 0, "x");
    paintFrame();
    const float typedH = state->rows.Get(1);
    const float typedBelowTop = state->rows.Prefix(2);
    const auto typedCaret = preview.ImeCaret();
    CHECK_NEAR(typedH, blankH, 0.5f);
    CHECK_NEAR(typedBelowTop, blankBelowTop, 0.5f);
    CHECK_NEAR(typedCaret.y, blankCaret.y, 0.5f);
    CHECK_NEAR(typedCaret.lineHeight, blankCaret.lineHeight, 0.5f);

    // More characters on the same line do not change the layout either.
    state->EditAt(state->buffer.LineEnd(1), 0, "yz");
    paintFrame();
    CHECK_NEAR(state->rows.Get(1), typedH, 0.5f);
    CHECK_NEAR(state->rows.Prefix(2), typedBelowTop, 0.5f);
}

TEST("preview: typing on an existing blank line does not shrink its row") {
    InstallServices();
    auto state = MakeState("第一行\n\n第二行\n");
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    const auto paintFrame = [&]() {
        wui::RecordingPaintContext frame;
        preview.PaintTree(frame, MakeThemePalette(kDefaultTheme));
    };
    paintFrame();
    // The blank line sits right before a paragraph, so its height already
    // matches the paragraph it becomes on the first keystroke.
    CHECK_NEAR(state->rows.Get(1), state->PreviewLinePitch(), 0.5f);
    const float blankBelow = state->rows.Prefix(2);
    CHECK_NEAR(state->rows.Get(0), state->PreviewLinePitch(), 0.5f);

    state->EditAt(state->buffer.LineStart(1), 0, "1");
    paintFrame();
    CHECK_NEAR(state->rows.Get(1), state->PreviewLinePitch(), 0.5f);
    CHECK_NEAR(state->rows.Prefix(2), blankBelow, 0.5f);
}

TEST("preview: caret geometry stays still when typing on a new blank line at EOF") {
    InstallServices();
    auto state = MakeState("还有脚注[1]和 高亮 的写法\n1\n");
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    const auto paintFrame = [&]() {
        wui::RecordingPaintContext frame;
        preview.PaintTree(frame, MakeThemePalette(kDefaultTheme));
    };
    state->caret = state->buffer.LineEnd(1);
    paintFrame();
    preview.OnKeyDown(wui::KeyReturn, 0);
    paintFrame();
    const auto blankCaret = preview.ImeCaret();
    const float blankBelow = state->rows.Prefix(2);
    CHECK_NEAR(state->rows.Get(1), state->PreviewLinePitch(), 0.5f);

    preview.OnChar(L'1');
    paintFrame();
    const auto typedCaret = preview.ImeCaret();
    CHECK_NEAR(typedCaret.y, blankCaret.y, 0.5f);
    CHECK_NEAR(typedCaret.lineHeight, blankCaret.lineHeight, 0.5f);
    CHECK_NEAR(state->rows.Prefix(2), blankBelow, 0.5f);
}

TEST("preview: blank lines before non-paragraph blocks keep their full row height") {
    InstallServices();
    auto state = MakeState("第一行\n\n# 标题\n\n");
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    const auto paintFrame = [&]() {
        wui::RecordingPaintContext frame;
        preview.PaintTree(frame, MakeThemePalette(kDefaultTheme));
    };
    paintFrame();
    // Blank line before a heading, and trailing blank line at document end.
    CHECK_NEAR(state->rows.Get(1), state->PreviewRowHeight(), 0.5f);
    CHECK_NEAR(state->rows.Get(3), state->PreviewLinePitch(), 0.5f);
    const float trailingBelow = state->rows.Prefix(3);

    // Typing on the blank line above the trailing empty line keeps one line
    // pitch, matching its empty height, so nothing moves.
    state->EditAt(state->buffer.LineStart(3), 0, "1");
    paintFrame();
    CHECK_NEAR(state->rows.Get(3), state->PreviewLinePitch(), 0.5f);
    CHECK_NEAR(state->rows.Prefix(3), trailingBelow, 0.5f);
}

TEST("mermaid: the starter flowchart inserted from the context menu is valid") {
    const std::string body = "flowchart TD\n    A[开始] --> B[结束]\n";
    const MermaidGraph graph = ParseMermaid(body);
    CHECK(graph.valid);
    CHECK(graph.kind == MermaidKind::Flowchart);
    CHECK(graph.nodes.size() >= 2);
}

// ===========================================================================
// 6. VSCode parity — heading typography, table selection and chords
// ===========================================================================

TEST("preview render: heading sizes and h1/h2 rules follow VSCode markdown.css") {
    InstallServices();
    auto state = MakeState(
        "# 一级\n\n## 二级\n\n### 三级\n\n#### 四级\n\n##### 五级\n\n###### 六级\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 1000.0f});
    preview.ForceLayout(wui::Size{640.0f, 1000.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    const std::string& ops = recorder.Text();
    // markdown.css at the 16 DIP body: 2em / 1.5em / 1.25em / 1em /
    // 0.875em / 0.85em, weight 600. The recorder prints sizes with two decimals.
    const auto sizeFor = [&ops](const std::string& label) -> std::string {
        const std::string needle = "text \"" + label + "\"";
        const size_t at = ops.find(needle);
        if (at == std::string::npos) return {};
        const size_t end = ops.find('\n', at);
        const std::string line = ops.substr(at, end == std::string::npos
                                                ? std::string::npos : end - at);
        const size_t sizeAt = line.find("size=");
        return sizeAt == std::string::npos ? std::string{}
                                           : line.substr(sizeAt + 5, 5);
    };
    CHECK_EQ(sizeFor("一级"), std::string("32.00"));
    CHECK_EQ(sizeFor("二级"), std::string("24.00"));
    CHECK_EQ(sizeFor("三级"), std::string("20.00"));
    CHECK_EQ(sizeFor("四级"), std::string("16.00"));
    CHECK_EQ(sizeFor("五级"), std::string("14.00"));
    CHECK_EQ(sizeFor("六级"), std::string("13.60"));
    CHECK(Contains(ops, "weight=2")); // WeightSemiBold
    // h1 and h2 each get a hairline under the text, h3..h6 do not.
    size_t ruleCount = 0;
    size_t pos = 0;
    while ((pos = ops.find("line ", pos)) != std::string::npos) { ++ruleCount; pos += 5; }
    CHECK(ruleCount >= 2);
}

TEST("preview render: closing ATX hashes are not painted as title text") {
    InstallServices();
    auto state = MakeState("## 标题 ##\n\n下一段\n");
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 600.0f});
    preview.ForceLayout(wui::Size{640.0f, 600.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    CHECK(Contains(recorder.Text(), "text \"标题\""));
    CHECK(!Contains(recorder.Text(), "text \"标题 ##\""));
}

TEST("preview render: ordered list items show their numbers instead of bullets") {
    InstallServices();
    auto state = MakeState("1. 第一项\n2. 第二项\n3. 第三项\n");
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 600.0f});
    preview.ForceLayout(wui::Size{640.0f, 600.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    const std::string ops = recorder.Text();
    CHECK(Contains(ops, "text \"1.\""));
    CHECK(Contains(ops, "text \"2.\""));
    CHECK(Contains(ops, "text \"3.\""));
    CHECK(Contains(ops, "text \"第一项\""));
    CHECK(!Contains(ops, "text \"·\""));
}

TEST("table: copied text and copied cells are classified separately") {
    using jrim::ClipboardKind;
    CHECK(ClipboardKindOf(L"甲乙", false, L"甲乙") == ClipboardKind::Text);
    CHECK(ClipboardKindOf(L"甲\t乙\n丙", true, L"甲\t乙\n丙") == ClipboardKind::Cells);
    // An outside copy wins over a stale snapshot from our own last copy.
    CHECK(ClipboardKindOf(L"甲\t乙", false, L"旧文本") == ClipboardKind::Cells);
    CHECK(ClipboardKindOf(L"普通文字", true, L"旧文本") == ClipboardKind::Text);
}

TEST("preview: a table drag crossing a border stays a cell-range drag") {
    InstallServices();
    auto state = MakeState(
        "| 甲乙丙丁 | 戊己 |\n| --- | --- |\n| 1 | 2 |\n");
    state->mode = Mode::Preview;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    wui::RecordingPaintContext warm; // establishes table geometry
    preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));

    preview.OnPointerDown(wui::Point{70.0f, 30.0f});
    preview.OnPointerMove(wui::Point{110.0f, 30.0f});
    CHECK(state->tableTextSel);
    const std::string chars = state->buffer.Slice(
        std::min(state->selAnchor, state->caret),
        std::max(state->selAnchor, state->caret) - std::min(state->selAnchor, state->caret));
    CHECK(!chars.empty());
    CHECK(chars.find('|') == std::string::npos); // a char drag never eats a border

    preview.OnPointerMove(wui::Point{430.0f, 70.0f}); // crosses into column 2
    CHECK(!state->tableTextSel);
    CHECK_EQ(state->selAnchor, static_cast<size_t>(-1));
    CHECK_EQ(state->tableSelCol1, 1u);
    // Coming back to the start cell must not silently become a character drag
    // that spans two cells again.
    preview.OnPointerMove(wui::Point{70.0f, 30.0f});
    CHECK(!state->tableTextSel);
    preview.OnPointerUp(wui::Point{70.0f, 30.0f});
}

TEST("shortcuts: Ctrl+P triggers PDF export binding without clashing with Ctrl+Shift+P") {
    jrim::ShortcutTable table;
    int exports = 0;
    CHECK(table.Add("Ctrl+P", [&]() { ++exports; }));
    using wui::ModCtrl;
    using wui::ModShift;
    using Clock = jrim::ShortcutTable::Clock;
    const auto now = Clock::now();
    std::vector<jrim::ShortcutTable::Action> fired;

    CHECK(table.OnKeyDown('P', ModCtrl, now, fired));
    CHECK_EQ(fired.size(), 1u);
    for (auto& fn : fired) fn();
    CHECK_EQ(exports, 1);

    fired.clear();
    CHECK(!table.OnKeyDown('P', ModCtrl | ModShift, now, fired));
    CHECK_EQ(exports, 1);
}

TEST("shortcuts: single chords and Ctrl+K V follow VSCode key dispatch") {
    jrim::ShortcutTable table;
    int previewToggles = 0;
    int splitToggles = 0;
    CHECK(table.Add("Ctrl+Shift+V", [&]() { ++previewToggles; }, true));
    CHECK(table.Add("Ctrl+K V", [&]() { ++splitToggles; }, true));
    using wui::ModCtrl;
    using wui::ModShift;
    using Clock = jrim::ShortcutTable::Clock;
    const auto now = Clock::now();
    std::vector<jrim::ShortcutTable::Action> fired;

    // Ctrl+Shift+V is consumed before the editor's Ctrl+V paste handler.
    CHECK(table.OnPriorityKeyDown('V', ModCtrl | ModShift, now, fired));
    CHECK_EQ(fired.size(), 1u);
    if (!fired.empty()) fired[0]();
    CHECK_EQ(previewToggles, 1);
    // A plain Ctrl+V must not trigger it.
    fired.clear();
    CHECK(!table.OnPriorityKeyDown('V', ModCtrl, now, fired));
    CHECK_EQ(previewToggles, 1);

    // Ctrl+K starts a chord; V (with or without Ctrl held) completes it.
    fired.clear();
    CHECK(table.OnPriorityKeyDown('K', ModCtrl, now, fired));
    CHECK(fired.empty());
    CHECK(table.Pending());
    CHECK(table.OnPriorityKeyDown('V', 0, now + std::chrono::milliseconds(40), fired));
    CHECK_EQ(fired.size(), 1u);
    if (!fired.empty()) fired[0]();
    CHECK_EQ(splitToggles, 1);

    fired.clear();
    CHECK(table.OnPriorityKeyDown('K', ModCtrl, now, fired));
    CHECK(table.OnPriorityKeyDown('V', ModCtrl, now + std::chrono::milliseconds(40), fired));
    if (!fired.empty()) fired[0]();
    CHECK_EQ(splitToggles, 2);

    // Esc cancels, and a stale prefix never fires after the timeout.
    fired.clear();
    CHECK(table.OnPriorityKeyDown('K', ModCtrl, now, fired));
    CHECK(table.OnPriorityKeyDown(wui::KeyEscape, 0, now, fired));
    CHECK(!table.Pending());
    CHECK(!table.OnPriorityKeyDown('V', 0, now, fired));
    CHECK(table.OnPriorityKeyDown('K', ModCtrl, now, fired));
    CHECK(table.Expire(now + std::chrono::milliseconds(1600)));
    fired.clear();
    CHECK(!table.OnPriorityKeyDown('V', 0, now + std::chrono::milliseconds(1700), fired));
    CHECK_EQ(splitToggles, 2);
}

TEST("fileassoc: open command quotes the executable and passes %1") {
    CHECK_EQ(jrim::fileassoc::OpenCommand(L"C:\\Program Files\\Jmark.exe"),
             std::wstring(L"\"C:\\Program Files\\Jmark.exe\" \"%1\""));
    CHECK(std::wstring(jrim::fileassoc::kProgId) == L"JmarkMarkdown");
}

TEST("shortcuts: punctuation keys bind for Typora / Obsidian view switches") {
    jrim::ShortcutTable table;
    int preview = 0, source = 0, split = 0, bold = 0;
    CHECK(table.Add("Ctrl+E", [&]() { ++preview; }, true));
    CHECK(table.Add("Ctrl+/", [&]() { ++source; }, true));
    CHECK(table.Add("Ctrl+Alt+\\", [&]() { ++split; }, true));
    CHECK(table.Add("Ctrl+B", [&]() { ++bold; }));
    using wui::ModCtrl;
    using wui::ModAlt;
    using Clock = jrim::ShortcutTable::Clock;
    const auto now = Clock::now();
    std::vector<jrim::ShortcutTable::Action> fired;

    CHECK(table.OnPriorityKeyDown('E', ModCtrl, now, fired));
    CHECK(table.OnPriorityKeyDown(0xBF, ModCtrl, now, fired));  // VK_OEM_2 '/'
    CHECK(table.OnPriorityKeyDown(0xDC, ModCtrl | ModAlt, now, fired)); // VK_OEM_5 '\'
    CHECK(table.OnKeyDown('B', ModCtrl, now, fired));
    CHECK_EQ(fired.size(), 4u);
    for (auto& action : fired) action();
    CHECK_EQ(preview, 1);
    CHECK_EQ(source, 1);
    CHECK_EQ(split, 1);
    CHECK_EQ(bold, 1);
}

TEST("format: inline wrap, headings, list prefix and indent go through undo") {
    InstallServices();
    auto state = MakeState("hello world\n");
    state->caret = 6;
    state->selAnchor = 11; // select "world"

    state->ApplyFormat(jrim::FormatCommand::Bold);
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("hello **world**\n"));
    CHECK_EQ(state->buffer.Slice(state->caret, state->selAnchor - state->caret), std::string("world"));
    state->Undo();
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("hello world\n"));

    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    state->ApplyFormat(jrim::FormatCommand::Heading2);
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("## hello world\n"));
    state->ApplyFormat(jrim::FormatCommand::HeadingUp);
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("# hello world\n"));
    state->ApplyFormat(jrim::FormatCommand::Paragraph);
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("hello world\n"));

    state->ApplyFormat(jrim::FormatCommand::InsertBulletList);
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("- hello world\n"));
    state->ApplyFormat(jrim::FormatCommand::Indent);
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("    - hello world\n"));
    state->ApplyFormat(jrim::FormatCommand::Outdent);
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("- hello world\n"));
    state->ApplyFormat(jrim::FormatCommand::InsertBulletList); // toggle off
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("hello world\n"));

    state->ApplyFormat(jrim::FormatCommand::InsertTable);
    CHECK(Contains(state->buffer.Slice(0, state->buffer.Size()), "| --- | --- |"));
    state->Undo();
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("hello world\n"));
}


// ===========================================================================
// 7. CommonMark / GFM inline parsing
// ===========================================================================

namespace {

std::string InlineDebug(const std::string& md, const InlineRefs* refs = nullptr) {
    std::string out;
    for (const auto& span : ParseInline(md, refs)) {
        out += "[";
        for (wchar_t ch : span.text) {
            out.push_back(ch < 0x80 ? static_cast<char>(ch) : '?');
        }
        out += ":" + std::to_string(span.flags) + "]";
    }
    return out;
}

} // namespace

TEST("inline: intraword underscores stay literal, asterisks can open/close") {
    CHECK(InlineDebug("foo_bar_baz") == "[foo_bar_baz:0]");
    CHECK(InlineDebug("foo*bar*baz") == "[foo:0][bar:2][baz:0]");
    CHECK(InlineDebug("_foo_") == "[foo:2]");
    CHECK_EQ(InlineDebug("***both***"), "[both:3]");
    CHECK(InlineDebug("**bold *and* more**") == "[bold :1][and:3][ more:1]");
}

TEST("inline: code spans win over emphasis and strip paired spaces") {
    CHECK(InlineDebug("`**not bold**`") == "[**not bold**:8]");
    CHECK(InlineDebug("`` a ` b ``") == "[a ` b:8]");
    CHECK(InlineDebug("`   `") == "[   :8]");
}

TEST("inline: escapes, entities and GFM strikethrough/highlight") {
    CHECK_EQ(InlineDebug("\\*literal\\*"), "[*literal*:0]");
    CHECK_EQ(InlineDebug("&amp; &copy; &#65;"), "[& ? A:0]");
    CHECK(InlineDebug("~~gone~~ ~one~ ==mark==") ==
          "[gone:4][ ~one~ :0][mark:32]");
}

TEST("inline: prose with single tildes or an @ sign is not linkified or struck") {
    // Ranges like 2.5~15m/FOV 7~75 use single tildes as separators; GFM
    // strikethrough needs the doubled marker, so single tildes stay literal.
    CHECK(InlineDebug("2.5~15m/FOV 7~75") == "[2.5~15m/FOV 7~75:0]");
    // An @ inside a product name is not an email address: a valid address needs
    // a dotted ASCII domain with an alphabetic TLD.
    CHECK(InlineDebug("TFT/OLED@60fps") == "[TFT/OLED@60fps:0]");
    CHECK(InlineDebug("user@host") == "[user@host:0]");
    CHECK(InlineDebug("mail me@example.com.") ==
          "[mail :0][me@example.com:16][.:0]");
    CHECK(InlineDebug("~~gone~~") == "[gone:4]");
}

TEST("inline: trailing hard-break slash, HTML tags and HTML5 entities") {
    CHECK_EQ(InlineDebug("foo\\"), "[foo:0]");
    CHECK_EQ(InlineDebug("<a href=\"/x\">foo</a>"), "[foo:0]");
    CHECK_EQ(InlineDebug("&copy"), "[?:0]");
    CHECK_EQ(InlineDebug("&AElig;"), "[?:0]");
}

TEST("inline: links, reference links, autolinks and footnote refs") {
    CHECK(InlineDebug("[label](url \"title\")") == "[label:16]");
    InlineRefs refs;
    refs.links[NormaliseLabel("Ref Label")] = "https://example.com";
    refs.links[NormaliseLabel("text")] = "https://shortcut.example";
    refs.footnotes["note"] = 3;
    CHECK(InlineDebug("[text][ref label]", &refs) == "[text:16]");
    CHECK_EQ(InlineDebug("[text]", &refs), "[text:16]");
    CHECK(InlineDebug("<https://example.com>") == "[https://example.com:16]");
    CHECK(InlineDebug("see https://example.com now") ==
          "[see :0][https://example.com:16][ now:0]");
    CHECK(InlineDebug("[^note]", &refs) == "[[3]:64]");
}

TEST("preview: consecutive quote lines paint one continuous vertical rule") {
    InstallServices();
    auto state = MakeState("> \n> \n> \n> \n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));

    // Quote accent bars are 3 DIP wide; collect them in paint order.
    std::vector<std::pair<float, float>> bars;
    for (const std::string& line : FillOps(recorder.Text())) {
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(line.c_str() + 5, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
            std::fabs(w - 3.0f) < 0.01f && h >= 20.0f && h <= 60.0f) {
            bars.push_back({y, y + h});
        }
    }
    CHECK_EQ(bars.size(), 4u);
    for (size_t i = 1; i < bars.size(); ++i) {
        CHECK(std::fabs(bars[i].first - bars[i - 1].second) < 0.01f);
    }
}

TEST("preview: a soft-wrapped quote line draws one bar across all visual rows") {
    InstallServices();
    std::string quote = "> ";
    for (int i = 0; i < 60; ++i) quote += "alpha beta gamma ";
    quote += "\n";
    auto state = MakeState(quote);
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));

    std::vector<std::pair<float, float>> bars;
    for (const std::string& line : FillOps(recorder.Text())) {
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(line.c_str() + 5, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
            std::fabs(w - 3.0f) < 0.01f && h > 26.0f) {
            bars.push_back({y, h});
        }
    }
    CHECK_EQ(bars.size(), 1u);
    if (bars.size() == 1u) {
        // Bar height is a whole number of wrapped text rows (not the 26 DIP
        // single-line minimum).
        const float rows = std::round(bars[0].second / state->PreviewLinePitch());
        CHECK(rows >= 4.0f);
        CHECK(std::fabs(bars[0].second - rows * state->PreviewLinePitch()) < 0.5f);
    }
}

TEST("preview: quote rules break only between separate or nested groups") {
    InstallServices();
    auto state = MakeState("> a\n>> b\n> c\n\n> d\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));

    struct Bar { float x, y, h; };
    std::vector<Bar> bars;
    for (const std::string& line : FillOps(recorder.Text())) {
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(line.c_str() + 5, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
            std::fabs(w - 3.0f) < 0.01f && h >= 20.0f && h <= 60.0f) {
            bars.push_back({x, y, h});
        }
    }
    // Outer rule spans the three adjacent lines; the inner one covers only ">> b";
    // the blank line separates the final "> d" rule.
    CHECK_EQ(bars.size(), 5u);
    if (bars.size() == 5u) {
        CHECK(std::fabs(bars[1].x - bars[0].x) < 0.01f);
        CHECK(bars[2].x > bars[0].x + 10.0f); // nested bar is indented
        CHECK(std::fabs(bars[2].y - bars[1].y) < 0.01f);
        CHECK(std::fabs(bars[1].y - bars[0].y - bars[0].h) < 0.01f);
        CHECK(std::fabs(bars[3].x - bars[0].x) < 0.01f);
        CHECK(std::fabs(bars[3].y - bars[1].y - bars[1].h) < 0.01f);
        CHECK(bars[4].y > bars[3].y + bars[3].h + 8.0f);
        CHECK(std::fabs(bars[4].x - bars[0].x) < 0.01f);
    }
}

TEST("state: ToggleTask flips the marker, keeps caret and undoes") {
    auto state = MakeState("- [ ] 待办\n- [x] 已完成\n1. [X] 有序\n");
    CHECK_EQ(state->doc.blocks.size(), (size_t)3);
    state->caret = 6;
    state->selAnchor = 3;
    CHECK(state->ToggleTask(0));
    CHECK(state->buffer.Line(0) == "- [x] 待办");
    CHECK(state->doc.blocks[0].taskDone);
    CHECK_EQ(state->caret, (size_t)6);
    CHECK_EQ(state->selAnchor, (size_t)3);
    CHECK(state->ToggleTask(1));
    CHECK(state->buffer.Line(1) == "- [ ] 已完成");
    CHECK(!state->doc.blocks[1].taskDone);
    CHECK(state->ToggleTask(2));
    CHECK(state->buffer.Line(2) == "1. [ ] 有序");
    CHECK(!state->ToggleTask(99));
    CHECK(state->ToggleTask(0));
    CHECK(state->buffer.Line(0) == "- [ ] 待办");
    state->Undo();
    CHECK(state->buffer.Line(0) == "- [x] 待办");
    state->Undo();
    CHECK(state->buffer.Line(2) == "1. [X] 有序");
}

TEST("preview: clicking a task checkbox toggles its state in the source") {
    InstallServices();
    auto state = MakeState("- [ ] first\n- [x] second\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});

    auto checkboxes = [&]() {
        wui::RecordingPaintContext recorder;
        preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
        std::vector<std::pair<float, float>> boxes;
        size_t pos = 0;
        while (pos < recorder.Text().size()) {
            const size_t end = recorder.Text().find('\n', pos);
            const std::string line = recorder.Text().substr(pos, end == std::string::npos
                ? std::string::npos : end - pos);
            if (line.rfind("stroke ", 0) == 0) {
                float x = 0, y = 0, w = 0, h = 0;
                if (std::sscanf(line.c_str() + 7, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
                    std::fabs(w - 15.0f) < 0.01f && std::fabs(h - 15.0f) < 0.01f &&
                    Contains(line, "w=1.3")) {
                    boxes.push_back({x + w * 0.5f, y + h * 0.5f});
                }
            }
            if (end == std::string::npos) break;
            pos = end + 1;
        }
        return boxes;
    };

    const auto first = checkboxes();
    CHECK_EQ(first.size(), 2u);
    if (first.size() == 2u) {
        const auto before = state->caret;
        const wui::Point p0{first[0].first, first[0].second};
        const wui::Point p1{first[1].first, first[1].second};
        preview.OnPointerDown(p0);
        CHECK(state->buffer.Line(0) == "- [x] first");
        CHECK(state->doc.blocks[0].taskDone);
        CHECK_EQ(state->caret, before);
        CHECK_EQ(state->selAnchor, static_cast<size_t>(-1));
        // Clicking the same box again unchecks it.
        preview.OnPointerDown(p0);
        CHECK(state->buffer.Line(0) == "- [ ] first");
        CHECK(!state->doc.blocks[0].taskDone);
        // An already-checked item unchecks on click.
        preview.OnPointerDown(p1);
        CHECK(state->buffer.Line(1) == "- [ ] second");
        CHECK(!state->doc.blocks[1].taskDone);
    }
}

TEST("preview: a completed - [X] task toggles on a single click, even twice in a row") {
    InstallServices();
    auto state = MakeState("- [X] done\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 420.0f, 600.0f});
    preview.ForceLayout(wui::Size{420.0f, 600.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));

    // Center of the painted 15x15 checkbox, from the stroke op.
    float bx = -1.0f, by = -1.0f;
    size_t pos = 0;
    while (pos < recorder.Text().size()) {
        const size_t end = recorder.Text().find('\n', pos);
        const std::string line = recorder.Text().substr(pos, end == std::string::npos
            ? std::string::npos : end - pos);
        if (line.rfind("stroke ", 0) == 0) {
            float x = 0, y = 0, w = 0, h = 0;
            if (std::sscanf(line.c_str() + 7, "%f %f %f %f", &x, &y, &w, &h) == 4 &&
                std::fabs(w - 15.0f) < 0.01f && Contains(line, "w=1.3")) {
                bx = x + w * 0.5f;
                by = y + h * 0.5f;
                break;
            }
        }
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    CHECK(bx > 0.0f);
    const wui::Point p{bx, by};
    // First click unchecks without needing a repaint between clicks; the cached
    // hit rect resolves its block by source line so a re-parse cannot stale it.
    preview.OnPointerDown(p);
    CHECK(state->buffer.Line(0) == "- [ ] done");
    preview.OnPointerDown(p);
    CHECK(state->buffer.Line(0) == "- [x] done");
}

TEST("math: greek, blackboard and script fonts render with the stripped res bundle") {
    InstallServices();
    const std::wstring exprs[] = {
        L"\\alpha + \\beta = \\gamma",
        L"\\alpha \\leq \\beta \\neq \\gamma",
        L"\\forall x \\in \\mathbb{R},\\ \\exists y > x",
        L"\\mathbb{R} \\ni x, \\quad \\mathcal{L}(x) = \\mathbf{v} \\cdot \\hat{n} + \\bar{y} + \\vec{z} + \\widetilde{abc} + \\textcolor{red}{\\sqrt{\\pi}}",
        L"\\mathfrak{H} = \\mathfrak{Z}",
        L"\u03b1 + \u03b2 = \u03b3",
        L"\\frac{1}{2} + \\sqrt{x} = y_1^2",
        L"\\sum_{i=1}^{n} i^2 = \\frac{n(n+1)(2n+1)}{6}",
    };
    for (const auto& e : exprs) {
        MathBitmap out;
        const bool ok = RenderMathBitmap(e, 24.0f, 0xFF303831u, out);
        CHECK(ok);
        CHECK(out.width > 4.0f && out.height > 4.0f);
    }
}

TEST("math: built-in demo has three formula groups that all typeset") {
    InstallServices();
    const std::string demo = DemoMarkdown();
    CHECK(Contains(demo, "**基础**"));
    CHECK(Contains(demo, "**中等**"));
    CHECK(Contains(demo, "**复杂**"));
    CHECK(Contains(demo, "Ctrl+V") && Contains(demo, "插入图片"));
    // Parse every "$$" block in the demo and confirm MicroTeX typesets it.
    size_t blocks = 0;
    size_t pos = 0;
    while ((pos = demo.find("$$", pos)) != std::string::npos) {
        const size_t end = demo.find("$$", pos + 2);
        CHECK(end != std::string::npos);
        if (end == std::string::npos) break;
        std::string latex = demo.substr(pos + 2, end - pos - 2);
        auto trim = [](std::string& s) {
            while (!s.empty() && (s.front() == '\n' || s.front() == '\r' || s.front() == ' ')) s.erase(s.begin());
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
        };
        trim(latex);
        MathBitmap out;
        CHECK(RenderMathBitmap(wui::Utf8ToWide(latex), 24.0f, 0xFF303831u, out));
        CHECK(out.width > 4.0f && out.height > 4.0f);
        ++blocks;
        pos = end + 2;
    }
    CHECK(blocks >= 5);
}

TEST("preview: Backspace, Delete and typing act on the whole selection") {
    InstallServices();
    auto state = MakeState("alpha beta gamma\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext warm;
    preview.PaintTree(warm, palette);

    // Select "beta " (6..11) with a backward drag and Backspace once.
    state->selAnchor = 11;
    state->caret = 6;
    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("alpha gamma\n"));
    CHECK_EQ(state->selAnchor, static_cast<size_t>(-1));

    // Select "gamma" (6..11) forward and Delete once.
    state->selAnchor = 6;
    state->caret = 11;
    CHECK(preview.OnKeyDown(wui::KeyDelete, 0));
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("alpha \n"));

    // Typing over a selection replaces the whole range in one edit.
    state->selAnchor = 0;
    state->caret = 5;
    CHECK(preview.OnChar(L'Z'));
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()), std::string("Z \n"));
}

TEST("preview: formula source Ctrl+A Backspace empties source but keeps edit height") {
    InstallServices();
    auto state = MakeState("$$\n\\frac{a}{b} + \\sqrt{x^2+y^2}\n$$\n\n普通段落\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext warm;
    preview.PaintTree(warm, palette);
    const float collapsedH = state->rows.Get(0);

    // Open the formula source editor.
    preview.OnPointerDown(wui::Point{60.0f, 10.0f + collapsedH * 0.3f});
    CHECK_EQ(state->activeVerbatim, static_cast<size_t>(0));
    wui::RecordingPaintContext expanded;
    preview.PaintTree(expanded, palette);
    const float expandedH = state->rows.Get(0);
    CHECK(expandedH > collapsedH);

    // Ctrl+A selects only the source between the "$$" fences, not the fences.
    CHECK(preview.OnKeyDown(0x41, wui::ModCtrl));
    const size_t srcStart = state->buffer.LineStart(1);
    const size_t srcEnd = state->buffer.LineEnd(1);
    CHECK_EQ(state->selAnchor, srcStart);
    CHECK_EQ(state->caret, srcEnd);

    // One Backspace empties the source while keeping the fences and edit height.
    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()),
             std::string("$$\n\n$$\n\n普通段落\n"));
    CHECK_EQ(state->activeVerbatim, static_cast<size_t>(0));
    wui::RecordingPaintContext after;
    preview.PaintTree(after, palette);
    const float afterH = state->rows.Get(0);
    CHECK(afterH > collapsedH);
    CHECK(std::fabs(afterH - expandedH) < 1.0f);

    // The blank source line is still editable: typing inserts between the fences.
    CHECK(preview.OnChar(L'x'));
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()),
             std::string("$$\nx\n$$\n\n普通段落\n"));
}

TEST("preview: mermaid source Ctrl+A Backspace keeps fences and edit height") {
    InstallServices();
    const std::string doc = "```mermaid\ngraph LR\n  A --> B\n```\n\n普通段落\n";
    auto state = MakeState(doc);
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext warm;
    preview.PaintTree(warm, palette);
    const float collapsedH = state->rows.Get(0);

    preview.OnPointerDown(wui::Point{60.0f, 10.0f + collapsedH * 0.3f});
    CHECK_EQ(state->activeVerbatim, static_cast<size_t>(0));
    wui::RecordingPaintContext expanded;
    preview.PaintTree(expanded, palette);
    const float expandedH = state->rows.Get(0);
    CHECK(expandedH > collapsedH);

    CHECK(preview.OnKeyDown(0x41, wui::ModCtrl));
    CHECK_EQ(state->selAnchor, state->buffer.LineStart(1));
    CHECK_EQ(state->caret, state->buffer.LineEnd(2));
    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()),
             std::string("```mermaid\n\n```\n\n普通段落\n"));
    CHECK_EQ(state->activeVerbatim, static_cast<size_t>(0));
    wui::RecordingPaintContext after;
    preview.PaintTree(after, palette);
    // The fences and the source editor remain; typing on the blank line works.
    CHECK(preview.OnChar(L'g'));
    CHECK_EQ(state->buffer.Slice(0, state->buffer.Size()),
             std::string("```mermaid\ng\n```\n\n普通段落\n"));
}

TEST("preview: formula source lines never fold inside their draw rect") {
    InstallServices();
    const std::string doc =
        "**复杂（独立）**：矩阵、行列式\n\n"
        "$$\n\\begin{equation}\n"
        "SSIM(x,y)=\\frac{\\left(2\\mu_x\\mu_y+c1\\right)\\left(\\sigma_{xy}+c2\\right)}\n"
        "{\\left(\\mu_x^2+\\mu_y^2+c1\\right)\\left(\\sigma_x^2+\\sigma_y^2+c2\\right)}\n"
        "\\end{equation}\n$$\n";
    auto state = MakeState(doc);
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 738.0f, 404.0f});
    preview.ForceLayout(wui::Size{738.0f, 404.0f});
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    wui::RecordingPaintContext warm;
    preview.PaintTree(warm, palette);
    size_t mathLine = static_cast<size_t>(-1);
    for (const auto& b : state->doc.blocks) {
        if (b.kind == BlockKind::Math) { mathLine = b.lineBegin; break; }
    }
    CHECK(mathLine != static_cast<size_t>(-1));
    const float blockY = state->rows.Prefix(mathLine) - state->previewScroll;
    preview.OnPointerDown(wui::Point{60.0f, blockY + 10.0f});
    CHECK_EQ(state->activeVerbatim, mathLine);

    // Edit the long source line so the tail line is at risk of shifting up.
    const size_t line3 = state->buffer.LineStart(mathLine + 3);
    state->caret = line3 + 20;
    preview.OnChar(L'x');
    wui::RecordingPaintContext edited;
    preview.PaintTree(edited, palette);

    // Every source text op must get a draw rect at least as wide as its own
    // measured advance plus slack; otherwise DWrite folds the tail glyphs onto
    // a second line inside the fixed codeLineH band, overlapping the next row.
    const std::string& ops = edited.Text();
    size_t checked = 0;
    std::istringstream iss(ops);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.rfind("text \"", 0) != 0) continue;
        const size_t q = line.find('"', 6);
        const size_t p = line.find(' ', q + 1);
        if (q == std::string::npos || p == std::string::npos) continue;
        const std::string text = line.substr(6, q - 6);
        if (!Contains(text, "equation") && !Contains(text, "SSIM") &&
            !Contains(text, "mu_x") && !Contains(text, "\\left")) continue;
        float x, y, w, h;
        CHECK(sscanf(line.c_str() + p, "%f %f %f %f", &x, &y, &w, &h) == 4);
        const float need = wui::TextSystem::Get()->Measure(
            wui::Utf8ToWide(text), 13.0f, wui::WeightNormal, L"Consolas").w;
        CHECK(w >= need + 8.0f);
        ++checked;
    }
    CHECK(checked >= 4);
    wui::TextSystem::Set(&g_fakeText);
}

TEST("preview: soft-break lines in one paragraph use uniform line pitch") {
    InstallServices();
    // Three consecutive source lines with no blank line between them are one
    // CommonMark paragraph (soft breaks). They must be spaced by LinePitch,
    // the same as an auto-wrapped line, not LinePitch + RowGap.
    auto state = MakeState("first soft line\nsecond soft line\nthird soft line\n\nseparate paragraph\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    CHECK_EQ(state->doc.blocks.size(), (size_t)4);
    for (size_t i = 0; i < 3; ++i) {
        CHECK_EQ(static_cast<int>(state->doc.blocks[i].kind),
                 static_cast<int>(BlockKind::Paragraph));
    }
    const float pitch = state->PreviewLinePitch();
    const float gap = state->PreviewRowGap();
    // A blank line below a paragraph omits the preceding gap and itself uses
    // one line pitch, so typing on it does not change any row height.
    CHECK_NEAR(state->rows.Get(0), pitch, 0.5f);
    CHECK_NEAR(state->rows.Get(1), pitch, 0.5f);
    CHECK_NEAR(state->rows.Get(2), pitch, 0.5f);
    CHECK_NEAR(state->rows.Get(3), pitch, 0.5f);
    CHECK_NEAR(state->rows.Get(4), pitch, 0.5f);

    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 620.0f, 600.0f});
    preview.ForceLayout(wui::Size{620.0f, 600.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));

    // Distinct y of non-empty text runs are the painted visual rows.
    std::vector<float> ys;
    std::istringstream iss(recorder.Text());
    std::string line;
    while (std::getline(iss, line)) {
        if (line.rfind("text \"", 0) != 0) continue;
        const size_t open = line.find('"');
        const size_t close = line.find('"', open + 1);
        if (close == std::string::npos || close == open + 1) continue;
        float x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(line.c_str() + close + 1, "%f %f %f %f", &x, &y, &w, &h) != 4) continue;
        if (std::find(ys.begin(), ys.end(), y) == ys.end()) ys.push_back(y);
    }
    std::sort(ys.begin(), ys.end());
    CHECK(ys.size() >= 4u);
    if (ys.size() >= 4u) {
        CHECK_NEAR(ys[1] - ys[0], pitch, 0.5f);
        CHECK_NEAR(ys[2] - ys[1], pitch, 0.5f);
        // A blank line still gives the second paragraph a full line of space.
        CHECK(ys[3] - ys[2] > pitch + gap - 0.5f);
    }
}


TEST("inline: link spans carry their resolved destination") {
    InlineRefs refs;
    refs.links[NormaliseLabel("Ref Label")] = "https://example.com/ref";
    refs.links[NormaliseLabel("shortcut")] = "https://shortcut.example";
    auto spans = ParseInline(
        "[label](https://example.com/a \"t\") [text][ref label] [shortcut] "
        "<https://auto.example> <me@example.com> www.site.example", &refs);
    auto destFor = [&](const std::wstring& label) {
        for (const auto& span : spans) {
            if ((span.flags & 16) && span.text == label) return span.dest;
        }
        return std::string("(missing)");
    };
    CHECK_EQ(destFor(L"label"), std::string("https://example.com/a"));
    CHECK_EQ(destFor(L"text"), std::string("https://example.com/ref"));
    CHECK_EQ(destFor(L"shortcut"), std::string("https://shortcut.example"));
    CHECK_EQ(destFor(L"https://auto.example"), std::string("https://auto.example"));
    CHECK_EQ(destFor(L"me@example.com"), std::string("mailto:me@example.com"));
    CHECK_EQ(destFor(L"www.site.example"), std::string("http://www.site.example"));
}

TEST("parser: details block collapses its body and toggles open") {
    InstallServices();
    auto state = MakeState(
        "<details><summary>引用 11 篇资料作为参考</summary>\n\n"
        "1. [GPU 渲染管线和硬件架构浅谈](https://cloud.tencent.com/developer/article/2016951)\n\n"
        "</details>\n");
    CHECK_EQ(state->doc.details.size(), (size_t)1);
    if (state->doc.details.size() == 1) {
        const Doc::DetailsGroup& group = state->doc.details[0];
        CHECK_EQ(group.startLine, (size_t)0);
        CHECK_EQ(group.endLine, (size_t)5);
        CHECK(group.hasSummary);
        CHECK(!group.open);
    }
    bool hasSummary = false, hasTag = false, hasOrdered = false;
    for (const Block& b : state->doc.blocks) {
        if (b.kind == BlockKind::DetailsSummary) {
            hasSummary = true;
            CHECK_EQ(state->buffer.Slice(b.summaryBegin, b.summaryEnd - b.summaryBegin),
                     std::string("引用 11 篇资料作为参考"));
        }
        if (b.kind == BlockKind::DetailsTag) hasTag = true;
        if (b.kind == BlockKind::Ordered) hasOrdered = true;
    }
    CHECK(hasSummary);
    CHECK(hasTag);
    CHECK(hasOrdered);
    // Collapsed by default: only the summary header keeps a row height.
    CHECK(state->rows.Get(0) > 0.0f);
    CHECK_NEAR(state->rows.Get(1), 0.0f, 0.01f);
    CHECK_NEAR(state->rows.Get(2), 0.0f, 0.01f);
    CHECK_NEAR(state->rows.Get(3), 0.0f, 0.01f);
    CHECK_NEAR(state->rows.Get(4), 0.0f, 0.01f);
    // Expanding restores the body rows; the closing tag stays hidden.
    CHECK(state->ToggleDetails(0));
    CHECK(state->doc.details[0].open);
    CHECK(state->rows.Get(2) > 0.0f);
    CHECK_NEAR(state->rows.Get(4), 0.0f, 0.01f);
    // Editing inside an expanded group keeps it open across the re-parse.
    const std::string all = state->buffer.Slice(0, state->buffer.Size());
    const size_t gpu = all.find("GPU");
    CHECK(gpu != std::string::npos);
    if (gpu != std::string::npos) {
        state->EditAt(gpu, 0, "X");
        CHECK_EQ(state->doc.details.size(), (size_t)1);
        if (state->doc.details.size() == 1) CHECK(state->doc.details[0].open);
        CHECK(state->rows.Get(2) > 0.0f);
        CHECK_EQ(state->buffer.Slice(gpu, 4), std::string("XGPU"));
    }
    CHECK(state->ToggleDetails(0));
    CHECK_NEAR(state->rows.Get(2), 0.0f, 0.01f);
}

TEST("parser: bare <details> and <summary> lines form one group") {
    InstallServices();
    auto state = MakeState(
        "<details open>\n"
        "<summary>标题</summary>\n"
        "\n"
        "正文\n"
        "</details>\n");
    CHECK_EQ(state->doc.details.size(), (size_t)1);
    if (state->doc.details.size() == 1) {
        const Doc::DetailsGroup& g = state->doc.details[0];
        CHECK_EQ(g.startLine, (size_t)0);
        CHECK_EQ(g.endLine, (size_t)5);
        CHECK(g.open);
        CHECK_EQ(g.summaryLine, (size_t)1);
    }
    CHECK_NEAR(state->rows.Get(0), 0.0f, 0.01f); // <details> line hidden
    CHECK(state->rows.Get(1) > 0.0f);            // summary header visible
    CHECK(state->rows.Get(3) > 0.0f);            // body visible because open
    CHECK_NEAR(state->rows.Get(4), 0.0f, 0.01f); // </details> hidden
    CHECK(state->ToggleDetails(0));
    CHECK_NEAR(state->rows.Get(3), 0.0f, 0.01f);
}

TEST("preview: details summary toggles and links are styled clickable") {
    InstallServices();
    auto state = MakeState(
        "<details><summary>引用 11 篇资料作为参考</summary>\n\n"
        "1. [GPU 渲染管线和硬件架构浅谈](https://cloud.tencent.com/developer/article/2016951)\n\n"
        "</details>\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 620.0f, 600.0f});
    preview.ForceLayout(wui::Size{620.0f, 600.0f});
    {
        wui::RecordingPaintContext collapsed;
        preview.PaintTree(collapsed, MakeThemePalette(kDefaultTheme));
        const std::string& ops = collapsed.Text();
        CHECK(Contains(ops, "引用 11 篇资料作为参考"));
        CHECK(Contains(ops, "▸") || Contains(ops, "▾"));
        CHECK(!Contains(ops, "GPU 渲染管线"));
        CHECK(!Contains(ops, "<details>"));
        CHECK(!Contains(ops, "<summary>"));
        CHECK(ops.find("line (") == std::string::npos);
    }
    // Clicking the summary expands the group; the body link is painted with
    // an underline and can be clicked into editable text.
    preview.OnPointerDown(wui::Point{80.0f, 18.0f});
    CHECK(state->doc.details.size() == 1 && state->doc.details[0].open);
    {
        wui::RecordingPaintContext expanded;
        preview.PaintTree(expanded, MakeThemePalette(kDefaultTheme));
        const std::string& ops = expanded.Text();
        CHECK(Contains(ops, "GPU 渲染管线和硬件架构浅谈"));
        CHECK(!Contains(ops, "<details>"));
        CHECK(ops.find("line (") != std::string::npos); // underlined link
    }
    std::string opened;
    int opens = 0;
    preview.OnOpenLink = [&](const std::string& url) { opened = url; ++opens; };
    // Plain click on the link text puts the caret inside the link and leaves
    // the edit area active; it does not open the browser.
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    preview.OnPointerDown(wui::Point{150.0f, 84.0f});
    const size_t lineStart = state->buffer.LineStart(2);
    CHECK(state->caret > lineStart + 4u && state->caret <= lineStart + 45u);
    CHECK_EQ(opens, 0);
    CHECK(!preview.HandleLinkClick(wui::Point{150.0f, 84.0f}, false));
    // Ctrl+click opens the destination instead of moving the caret.
    const size_t caretBefore = state->caret;
    CHECK(preview.HandleLinkClick(wui::Point{150.0f, 84.0f}, true));
    CHECK_EQ(opens, 1);
    CHECK_EQ(opened, std::string("https://cloud.tencent.com/developer/article/2016951"));
    CHECK_EQ(state->caret, caretBefore);
    // Clicking the header again folds the group back.
    preview.OnPointerDown(wui::Point{80.0f, 18.0f});
    CHECK(state->doc.details.size() == 1 && !state->doc.details[0].open);
    wui::RecordingPaintContext folded;
    preview.PaintTree(folded, MakeThemePalette(kDefaultTheme));
    CHECK(!Contains(folded.Text(), "GPU 渲染管线"));
}

// ===========================================================================
// 8. Inline markup reveal while editing + inline-code pill (body & table)
// ===========================================================================

TEST("inline: every construct records its raw source range") {
    const auto find = [](const std::vector<InlineSpan>& spans, const std::string& needle) {
        for (const auto& sp : spans) {
            if (sp.flags & jrim::kInlineRevealed) continue;
            std::string narrow;
            for (wchar_t ch : sp.text) narrow.push_back(ch < 0x80 ? static_cast<char>(ch) : '?');
            if (narrow == needle) return sp;
        }
        return InlineSpan{};
    };
    const std::string md = "a `code` **bold** [link](https://x.test) $x$";
    const auto spans = ParseInline(md);
    const InlineSpan code = find(spans, "code");
    const InlineSpan bold = find(spans, "bold");
    const InlineSpan link = find(spans, "link");
    CHECK_EQ(code.rawBegin, md.find('`'));
    CHECK_EQ(code.rawEnd, md.find('`') + 6);
    CHECK_EQ(bold.rawBegin, md.find("**bold**"));
    CHECK_EQ(bold.rawEnd, md.find("**bold**") + 8);
    CHECK_EQ(link.rawBegin, md.find("[link]"));
    CHECK_EQ(link.rawEnd, md.find(")") + 1);
}

TEST("inline: revealAt expands the innermost construct under the caret") {
    const std::string md = "see `a` and **b** and [c](https://x.test)";
    const auto rawAt = [&](size_t at) -> std::string {
        for (const auto& sp : ParseInline(md, nullptr, at)) {
            if (!(sp.flags & jrim::kInlineRevealed)) continue;
            std::string raw;
            for (wchar_t ch : sp.text) raw.push_back(ch < 0x80 ? static_cast<char>(ch) : '?');
            return raw;
        }
        return {};
    };
    CHECK_EQ(rawAt(md.find('`') + 2), "`a`");
    CHECK_EQ(rawAt(md.find("**b**") + 3), "**b**");
    CHECK_EQ(rawAt(md.find("[c]") + 2), "[c](https://x.test)");
    // Caret in plain prose: nothing revealed.
    CHECK_EQ(rawAt(1), "");
    // The revealed span carries exact per-character source byte ranges.
    for (const auto& sp : ParseInline(md, nullptr, md.find('`') + 2)) {
        if (!(sp.flags & jrim::kInlineRevealed)) continue;
        CHECK_EQ(sp.src.front(), md.find('`'));
        CHECK_EQ(sp.srcEnd.back(), md.find('`') + 3);
    }
}

TEST("preview render: inline code gets a pill and caret reveals raw markup in body") {
    InstallServices();
    auto state = MakeState("使用 `std::vector` 和 **加粗** 与 [链接](https://x.test)。\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 600.0f});
    preview.ForceLayout(wui::Size{640.0f, 600.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    // Caret at byte 0: rendered form, no raw backticks / asterisks, but a pill
    // (rounded rect) is painted behind the code run.
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    wui::RecordingPaintContext rendered;
    preview.PaintTree(rendered, palette);
    CHECK(Contains(rendered.Text(), "std::vector"));
    CHECK(!Contains(rendered.Text(), "`std::vector`"));
    CHECK(!Contains(rendered.Text(), "**"));
    CHECK(Contains(rendered.Text(), "fillrr ")); // pill background

    // Move caret inside the code span: raw backticks are revealed.
    const size_t codeAt = state->buffer.Slice(0, state->buffer.Size()).find("std::vector");
    state->caret = codeAt + 3;
    wui::RecordingPaintContext codeEdit;
    preview.PaintTree(codeEdit, palette);
    CHECK(Contains(codeEdit.Text(), "`std::vector`"));
    CHECK(!Contains(codeEdit.Text(), "**"));

    // Caret inside the bold span: raw asterisks are revealed.
    const size_t boldAt = state->buffer.Slice(0, state->buffer.Size()).find("加粗");
    state->caret = boldAt;
    wui::RecordingPaintContext boldEdit;
    preview.PaintTree(boldEdit, palette);
    CHECK(Contains(boldEdit.Text(), "**"));
}

TEST("preview render: table cells paint inline code, bold and links with caret reveal") {
    InstallServices();
    auto state = MakeState(
        "| 名称 | 说明 |\n"
        "| --- | --- |\n"
        "| `code` | **粗体** 和 [链接](https://x.test) |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 720.0f, 600.0f});
    preview.ForceLayout(wui::Size{720.0f, 600.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    wui::RecordingPaintContext rendered;
    preview.PaintTree(rendered, palette);
    const std::string& ops = rendered.Text();
    CHECK(Contains(ops, "code"));
    // CJK cell glyphs are laid out one word per character.
    CHECK(Contains(ops, "\xE7\xB2\x97") && Contains(ops, "\xE4\xBD\x93")); // 粗体
    CHECK(Contains(ops, "\xE9\x93\xBE") && Contains(ops, "\xE6\x8E\xA5")); // 链接
    CHECK(!Contains(ops, "`code`"));
    CHECK(!Contains(ops, "**"));
    CHECK(ops.find("line (") != std::string::npos); // link underline
    CHECK(Contains(ops, "fillrr "));                // inline-code pill

    // Caret inside the cell's code span reveals its backticks, and clicking the
    // revealed glyphs places the caret at a matching source byte offset.
    const std::string doc = state->buffer.Slice(0, state->buffer.Size());
    const size_t codeAt = doc.find("`code`") + 2;
    state->caret = codeAt;
    wui::RecordingPaintContext edit;
    preview.PaintTree(edit, palette);
    CHECK(Contains(edit.Text(), "`code`"));
    const auto revealText = PaintTexts(edit.Text());
    const PaintText* codeGlyph = nullptr;
    for (const auto& item : revealText) {
        if (item.text == "`code`") { codeGlyph = &item; break; }
    }
    CHECK(codeGlyph != nullptr);
    if (codeGlyph) {
        preview.OnPointerDown(wui::Point{codeGlyph->x + 3.0f, codeGlyph->y + 6.0f});
        CHECK(state->caret >= doc.find("`code`") && state->caret <= doc.find("`code`") + 6);
    }
}

TEST("preview render: a revealed long link wraps completely inside a narrow table cell") {
    InstallServices();
    auto state = MakeState(
        "| 仓库 | 定位 |\n"
        "| --- | --- |\n"
        "| **[KerneTile-Core](https://github.com/Laster-dev/KerneTile-Core)** | **底层 2D 绘制内核** |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 720.0f, 420.0f});
    preview.ForceLayout(wui::Size{720.0f, 420.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    const std::string doc = state->buffer.Slice(0, state->buffer.Size());
    const std::string raw = "[KerneTile-Core](https://github.com/Laster-dev/KerneTile-Core)";

    // With the caret elsewhere, only the rendered link label is painted.
    wui::RecordingPaintContext rendered;
    preview.PaintTree(rendered, palette);
    // Table cells paint one word per text op, and soft-break delimiters split a
    // word (e.g. "KerneTile-" / "Core"), so reconstruct each visual row before
    // asserting the label is intact and the URL is not revealed.
    std::vector<std::pair<float, std::string>> renderedRows;
    for (const auto& item : PaintTexts(rendered.Text())) {
        bool found = false;
        for (auto& r : renderedRows) {
            if (std::fabs(r.first - item.y) < 1.0f) { r.second += item.text; found = true; break; }
        }
        if (!found) renderedRows.push_back({item.y, item.text});
    }
    bool labelIntact = false;
    for (const auto& r : renderedRows) if (Contains(r.second, "KerneTile-Core")) labelIntact = true;
    CHECK(labelIntact);
    CHECK(!Contains(rendered.Text(), "https://github.com"));

    // Caret inside the link: reveal the FULL raw markup (no clipping). The
    // revealed link wraps across several visual rows and keeps its link style
    // (underline / accent), not a monospace code pill.
    state->caret = doc.find("KerneTile-Core") + 3;
    wui::RecordingPaintContext edit;
    preview.PaintTree(edit, palette);
    std::string joined;
    std::vector<PaintText> glyphs;
    for (const auto& item : PaintTexts(edit.Text())) {
        glyphs.push_back(item);
        joined += item.text;
    }
    CHECK(joined.find(raw) != std::string::npos);
    // The revealed link wraps onto several visual rows (header row is one, the
    // revealed data cell spans >=2), so the paint has >=3 distinct y positions.
    std::vector<float> ys;
    for (const auto& g : glyphs) {
        bool seen = false;
        for (float y : ys) if (std::fabs(y - g.y) < 1.0f) { seen = true; break; }
        if (!seen) ys.push_back(g.y);
    }
    CHECK(ys.size() >= 3);
    CHECK(edit.Text().find("line (") != std::string::npos);
    // Clicking a revealed glyph lands on a source byte inside the link's raw range.
    const size_t rawBegin = doc.find(raw);
    const PaintText* hit = nullptr;
    for (const auto& g : glyphs) {
        if (g.text.find("github") != std::string::npos) { hit = &g; break; }
    }
    if (hit) {
        preview.OnPointerDown(wui::Point{hit->x + 3.0f, hit->y + 6.0f});
        CHECK(state->caret >= rawBegin && state->caret <= rawBegin + raw.size());
    }
}

TEST("preview: typing in a table cell keeps measured row height (no scroll jump)") {
    InstallServices();
    auto state = MakeState(
        "| 层 | 达框架质量 | 停留在 sample 质量 |\n"
        "|---|---|---|\n"
        "| 窗口 | 图标 | 无边框 |\n"
        "| 渲染 | PaintCtx | 生产 HWND |\n"
        "| 帧泵 | dt 注入 | 16ms 轮询 |\n"
        "| 布局 | 两档失效 | 无布局队列 |\n"
        "| 主题 | token 解析 | 12 固定 Token |\n"
        "| 服务\n"
        " | 工厂齐全 | 裸指针所有权 |\n"
        "\n"
        "机制性结论：一段很长的后续段落文字用于观察滚动是否跳动。\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 760.0f, 500.0f});
    preview.ForceLayout(wui::Size{760.0f, 500.0f});
    state->ParseBudget(10000, 500.0);
    preview.SetFocused(true);
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    const std::string doc = state->buffer.Slice(0, state->buffer.Size());
    const size_t serviceAt = doc.find("服务") + 6; // UTF-8 "服务" is 6 bytes

    // Paint once so the table's real measured height is written into rows.
    state->caret = serviceAt;
    wui::RecordingPaintContext first;
    preview.PaintTree(first, palette);
    const float before = state->rows.Total();
    CHECK(before > 0.0f);

    // Typing a character in the cell re-runs InvalidateFrom -> ParseBudget ->
    // ApplyBlockRowHeight. It must not collapse the table's measured height to
    // the LineHeight()*lines estimate, or the absolute previewScroll would jump.
    preview.OnChar(L'x');
    const float after = state->rows.Total();
    CHECK(std::fabs(after - before) < 1.0f);
    wui::RecordingPaintContext second;
    preview.PaintTree(second, palette);
    CHECK(std::fabs(state->rows.Total() - before) < 1.0f);
    CHECK(state->previewScroll == 0.0f);
}

TEST("preview render: table columns are sized by content, not evenly split") {
    InstallServices();
    auto state = MakeState(
        "| 层 | 达框架质量 | 停留在 sample 质量 |\n"
        "| --- | --- | --- |\n"
        "| 窗口 | 图标 | 无边框/标题栏命中/WM_NCCALCSIZE/WM_NCHITTEST/最小尺寸/圆角/双击最大化 |\n"
        "| 渲染引擎 | PaintCtx 抽象 | 生产 HWND 后端只在 samples/shared |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 760.0f, 500.0f});
    preview.ForceLayout(wui::Size{760.0f, 500.0f});
    wui::RecordingPaintContext paint;
    preview.PaintTree(paint, MakeThemePalette(kDefaultTheme));
    // Vertical border lines give the column boundaries: "line (x,y)-(x,y)".
    std::vector<float> xs;
    const std::string& ops = paint.Text();
    size_t pos = 0;
    while ((pos = ops.find("line (", pos)) != std::string::npos) {
        float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        if (std::sscanf(ops.c_str() + pos + 6, "%f,%f)-(%f,%f)",
                        &x1, &y1, &x2, &y2) == 4 &&
            std::fabs(x1 - x2) < 0.01f && y2 > y1) {
            if (xs.empty() || std::fabs(xs.back() - x1) > 0.01f) xs.push_back(x1);
        }
        pos += 6;
    }
    CHECK(xs.size() >= 4); // 4 borders for 3 columns
    if (xs.size() < 4) return;
    const float w0 = xs[1] - xs[0]; // "层" - narrow first column
    const float w1 = xs[2] - xs[1]; // "达框架质量" - medium
    const float w2 = xs[3] - xs[2]; // long descriptions - widest
    CHECK(w2 > w1 && w1 > w0);       // strictly increasing by content, not even
    CHECK(w0 < (xs[3] - xs[0]) / 3.0f); // narrow column stays below the even share
    // Short labels in the first column (2 and 4 CJK chars) must not wrap. CJK
    // cells are laid out one glyph per word, so group the first column's text
    // ops by visual row and join them to reconstruct each label.
    std::vector<std::pair<float, std::string>> rows;
    for (const auto& item : PaintTexts(ops)) {
        if (item.x < xs[0] - 1.0f || item.x >= xs[1] - 1.0f) continue;
        bool found = false;
        for (auto& r : rows) {
            if (std::fabs(r.first - item.y) < 1.0f) { r.second += item.text; found = true; break; }
        }
        if (!found) rows.push_back({item.y, item.text});
    }
    bool hasWindow = false, hasFour = false;
    for (const auto& r : rows) {
        if (r.second.find("\xE7\xAA\x97\xE5\x8F\xA3") != std::string::npos) hasWindow = true; // 窗口
        if (r.second.find("\xE6\xB8\xB2\xE6\x9F\x93\xE5\xBC\x95\xE6\x93\x8E") != std::string::npos) hasFour = true; // 渲染引擎
    }
    CHECK(hasWindow);
    CHECK(hasFour);
}

TEST("preview: Latin tokens break at soft delimiters, never mid-word") {
    InstallServices();
    auto state = MakeState(
        "| Jmark 行为 | Jmark 证据 |\n"
        "| --- | --- |\n"
        "| SourceEditor/Preview/FindBar 全自绘 | `Widgets.h:82-145,151-234,267-296` |\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 720.0f, 420.0f});
    preview.ForceLayout(wui::Size{720.0f, 420.0f});
    wui::RecordingPaintContext paint;
    preview.PaintTree(paint, MakeThemePalette(kDefaultTheme));

    std::vector<std::string> words;
    for (const auto& item : PaintTexts(paint.Text())) words.push_back(item.text);
    // No painted word may be a mid-token fragment such as "SourceEd" or "W"
    // that was split inside "SourceEditor" / "Widgets.h".
    for (const auto& w : words) {
        CHECK(w != "SourceEd");
        CHECK(w != "SourceEditor/Preview/FindBa");
        CHECK(w != "W");
    }
    // Soft-break units starting a Latin path are kept whole: "SourceEditor/",
    // "Preview/", "Widgets." are each painted as one piece.
    bool hasSourceEditorSlash = false, hasPreviewSlash = false, hasWidgetsDot = false;
    for (const auto& w : words) {
        if (Contains(w, "SourceEditor/")) hasSourceEditorSlash = true;
        if (Contains(w, "Preview/")) hasPreviewSlash = true;
        if (Contains(w, "Widgets.")) hasWidgetsDot = true;
    }
    CHECK(hasSourceEditorSlash);
    CHECK(hasPreviewSlash);
    CHECK(hasWidgetsDot);
}




TEST("preview render: table code cells paint one pill per span, not per soft-break chunk") {
    InstallServices();
    auto state = MakeState(
        "| A | B |\n"
        "| --- | --- |\n"
        "| `win-default` | `win-pure-gdi` / `win-clangcl` |\n");
    state->theme = Theme::Dark;
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 900.0f, 600.0f});
    preview.ForceLayout(wui::Size{900.0f, 600.0f});
    state->caret = 0;
    state->selAnchor = static_cast<size_t>(-1);
    wui::RecordingPaintContext rendered;
    preview.PaintTree(rendered, MakeThemePalette(Theme::Dark));
    const std::string& ops = rendered.Text();

    // One pill for `win-default` + two pills in the second cell = 3, not 7
    // overlapping capsules at '-' boundaries.
    size_t pills = 0, pos = 0;
    while ((pos = ops.find("fillrr ", pos)) != std::string::npos) { ++pills; pos += 7; }
    CHECK_EQ(pills, 3u);
    CHECK(Contains(ops, "\"win-default\""));
    CHECK(Contains(ops, "\"win-pure-gdi\""));
    CHECK(Contains(ops, "\"win-clangcl\""));

    // The capsule's left padding/rounded end sits left of the first glyph and
    // must not be clipped by the cell's content clip rect.
    const size_t textAt = ops.find("text \"win-default\" ");
    CHECK(textAt != std::string::npos);
    float textX = 0.0f, textY = 0.0f, textW = 0.0f, textH = 0.0f;
    CHECK(sscanf(ops.c_str() + textAt + strlen("text \"win-default\" "), "%f %f %f %f",
                 &textX, &textY, &textW, &textH) == 4);
    const size_t pillAt = ops.find("fillrr ");
    CHECK(pillAt != std::string::npos && pillAt < textAt);
    float pillX = 0.0f, pillY = 0.0f, pillW = 0.0f, pillH = 0.0f;
    CHECK(sscanf(ops.c_str() + pillAt + strlen("fillrr "), "%f %f %f %f",
                 &pillX, &pillY, &pillW, &pillH) == 4);
    CHECK(pillX < textX - 1.0f);
    CHECK(pillX + pillW > textX + textW - 9.0f); // right padding survives too
    const size_t clipAt = ops.rfind("pushclip ", textAt);
    CHECK(clipAt != std::string::npos);
    float clipX = 0.0f, clipY = 0.0f, clipW = 0.0f, clipH = 0.0f;
    CHECK(sscanf(ops.c_str() + clipAt + strlen("pushclip "), "%f %f %f %f",
                 &clipX, &clipY, &clipW, &clipH) == 4);
    CHECK(clipX <= pillX + 0.01f);

    // Caret inside the span reveals backticks and still paints one raw capsule.
    const std::string doc = state->buffer.Slice(0, state->buffer.Size());
    state->caret = doc.find("`win-default`") + 3;
    wui::RecordingPaintContext revealedRec;
    preview.PaintTree(revealedRec, MakeThemePalette(Theme::Dark));
    CHECK(Contains(revealedRec.Text(), "`win-default`"));
    size_t revealedPills = 0;
    pos = 0;
    while ((pos = revealedRec.Text().find("fillrr ", pos)) != std::string::npos) {
        ++revealedPills;
        pos += 7;
    }
    CHECK_EQ(revealedPills, 3u);
}

// ---------------------------------------------------------------------------
// PDF export: pure pagination & print palette (no D2D / printer needed)
// ---------------------------------------------------------------------------

TEST("pdf: pagination breaks at block boundaries and covers document contiguously") {
    const std::vector<PageSpan> blocks = {{0.0f, 90.0f}, {95.0f, 200.0f}, {205.0f, 340.0f},
                                          {345.0f, 460.0f}, {465.0f, 590.0f}};
    const auto pages = PaginateSlices(blocks, 250.0f);
    CHECK(pages.size() >= 2u);
    CHECK(!pages.empty());
    CHECK_NEAR(pages.front().top, 0.0, 1e-4);
    for (size_t i = 0; i < pages.size(); ++i) {
        CHECK(pages[i].bottom > pages[i].top);
        CHECK(pages[i].bottom - pages[i].top <= 250.01f);
        if (i > 0) CHECK_NEAR(pages[i].top, pages[i - 1].bottom, 1e-4);
    }
    CHECK_NEAR(pages.back().bottom, 590.0, 1e-3);
    // 每页优先落在块末尾（0-200 / 200-340 / 340-590）
    CHECK_EQ(pages.size(), 3u);
    if (pages.size() == 3u) {
        CHECK_NEAR(pages[0].bottom, 200.0, 1e-4);
        CHECK_NEAR(pages[1].top, 200.0, 1e-4);
        CHECK_NEAR(pages[1].bottom, 340.0, 1e-4);
        CHECK_NEAR(pages[2].top, 340.0, 1e-4);
    }
}

TEST("pdf: pagination hard-cuts oversized blocks with no gap or overlap") {
    const std::vector<PageSpan> blocks = {{0.0f, 40.0f}, {40.0f, 940.0f}, {940.0f, 1000.0f}};
    const float contentH = 300.0f;
    const auto pages = PaginateSlices(blocks, contentH);
    CHECK_EQ(pages.size(), 4u);
    CHECK_NEAR(pages.front().top, 0.0, 1e-4);
    for (size_t i = 0; i < pages.size(); ++i) {
        CHECK(pages[i].bottom - pages[i].top <= contentH + 0.01f);
        // 非末页都必须用满整页，不能因前面只有一小块而把巨块留到下一页
        if (i + 1 < pages.size()) CHECK_NEAR(pages[i].bottom - pages[i].top, contentH, 0.01);
        if (i > 0) CHECK_NEAR(pages[i].top, pages[i - 1].bottom, 1e-4);
    }
    CHECK_NEAR(pages.back().bottom, 1000.0, 1e-3);

    // 随机多块高度：覆盖区间恒为 [0, maxBottom] 且相邻页首尾相接
    std::mt19937 rng(20261224);
    std::uniform_real_distribution<float> dist(10.0f, 800.0f);
    for (int iter = 0; iter < 200; ++iter) {
        std::vector<PageSpan> rnd;
        float y = 0.0f;
        for (int k = 0; k < 40; ++k) {
            const float h = dist(rng);
            rnd.push_back({y, y + h});
            y += h;
        }
        const auto rp = PaginateSlices(rnd, 500.0f);
        CHECK(!rp.empty());
        CHECK_NEAR(rp.front().top, 0.0, 1e-4);
        CHECK_NEAR(rp.back().bottom, y, 0.02);
        for (size_t i = 0; i < rp.size(); ++i) {
            CHECK(rp[i].bottom > rp[i].top);
            CHECK(rp[i].bottom - rp[i].top <= 500.01f);
            if (i > 0) CHECK_NEAR(rp[i].top, rp[i - 1].bottom, 1e-4);
        }
    }
}

TEST("pdf: pagination keeps headings with next block and snaps code hard cuts to line gaps") {
    const std::vector<PageSpan> blocks = {{0.0f, 600.0f, false, 0.0f, 0.0f},
                                          {610.0f, 660.0f, true, 0.0f, 0.0f},
                                          {665.0f, 885.0f, false, 0.0f, 0.0f}};
    const auto p1 = PaginateSlices(blocks, 700.0f);
    CHECK_EQ(p1.size(), 2u);
    if (p1.size() == 2u) CHECK_NEAR(p1[0].bottom, 610.0, 1e-4); // 回退到标题块起点

    // 标题恰好是页首第一个块时不能回退到 <= pos（防止死循环）
    const std::vector<PageSpan> firstHeading = {{0.0f, 60.0f, true, 0.0f, 0.0f},
                                                {65.0f, 1500.0f, false, 0.0f, 0.0f}};
    const auto p2 = PaginateSlices(firstHeading, 700.0f);
    CHECK(p2.size() >= 2u);
    CHECK(p2[0].bottom > p2[0].top);

    const std::vector<PageSpan> code = {{0.0f, 1000.0f, false, 16.0f, 21.0f}};
    const auto cp = PaginateSlices(code, 200.0f);
    CHECK(cp.size() > 1u);
    for (size_t i = 0; i + 1 < cp.size(); ++i) {
        const float rel = cp[i].bottom - (code[0].top + 16.0f - 0.5f);
        const float k = std::round(rel / 21.0f);
        CHECK(std::fabs(rel - k * 21.0f) < 1e-2f);
    }
}

TEST("pdf: pagination handles empty and degenerate inputs") {
    const auto blank = PaginateSlices({}, 900.0f);
    CHECK_EQ(blank.size(), 1u);
    CHECK_NEAR(blank[0].top, 0.0, 1e-4);
    CHECK_NEAR(blank[0].bottom, 900.0, 1e-4);
    CHECK(PaginateSlices({}, 0.0f).empty());
    CHECK(PaginateSlices({}, -10.0f).empty());
}

TEST("pdf: goldprint palette is white paper and never entered by theme cycling") {
    const wui::ThemePalette p = MakeGoldPrintPalette();
    CHECK(p.colors[static_cast<int>(wui::Token::AppBackground)] == Rgb(0xFFFFFF));
    CHECK(p.colors[static_cast<int>(wui::Token::CardBackground)] == Rgb(0xFFFFFF));
    CHECK(p.colors[static_cast<int>(wui::Token::TextPrimary)] == Rgb(0x262421));
    CHECK(p.colors[static_cast<int>(wui::Token::Accent)] == Rgb(0xB08D4B));
    CHECK(!ThemeIsDark(Theme::GoldPrint));
    CHECK(goldprint::HeadingInk.r > goldprint::HeadingInk.b); // 暗金偏黑：R>B
    CHECK(goldprint::HeadingInk.r < 0.3f);                    // 明度足够低，不刺眼
    Theme t = Theme::Paper;
    for (int i = 0; i < 32; ++i) {
        t = CycleTheme(t);
        CHECK(t != Theme::GoldPrint);
    }
}

TEST("pdf: print spans and slice replay work on a multi-block preview") {
    auto state = std::make_shared<AppState>();
    std::string md;
    for (int i = 0; i < 30; ++i) {
        md += "## 第 " + std::to_string(i + 1) + " 节标题\n\n";
        md += "这是一段用于 PDF 导出分页验证的正文，包含 **粗体** 与 `inline()` 代码。\n\n";
    }
    state->SetText(md);
    state->ParseBudget(100000, 500.0); // SetText 只启动流式解析，测试需显式推完
    state->theme = Theme::GoldPrint;
    state->mode = Mode::Preview;
    state->fontScale = 1.0f;
    PreviewWidget preview(state);
    preview.SetPrintBounds(wui::Rect{0.0f, 0.0f, 794.0f, 1123.0f});
    const auto spans = preview.MeasurePrintSpans(MakeGoldPrintPalette());
    CHECK(spans.size() >= 50u);
    CHECK(!spans.empty() && spans.back().bottom > 1200.0f);
    if (spans.empty()) return;

    // 对跨页区间重放到 RecordingPaintContext：应当产生文字绘制指令
    wui::RecordingPaintContext rec;
    preview.PaintPrintSlice(rec, MakeGoldPrintPalette(), spans[0].top,
                            spans[0].top + 700.0f, 68.0f);
    CHECK(!rec.Text().empty());
    CHECK(Contains(rec.Text(), "text "));

    // 最后一页右下角署名：含 logo 底章与「Jmark / markdown editor print」文字
    wui::RecordingPaintContext markRec;
    preview.PaintPrintColophon(markRec, 742.0f, 1083.0f);
    CHECK(Contains(markRec.Text(), "Jmark"));
    CHECK(Contains(markRec.Text(), "markdown editor print"));
}

TEST("slash trigger: only line start or whitespace outside code and math") {
    auto t = DetectSlashTrigger("/", 1, false);
    CHECK(t.active);
    CHECK(t.slashRel == 0);
    CHECK(t.query.empty());

    t = DetectSlashTrigger("  /h1", 5, false);
    CHECK(t.active);
    CHECK(t.slashRel == 2);
    CHECK(t.query == L"h1");

    t = DetectSlashTrigger("前文 /表格", std::string("前文 /表格").size(), false);
    CHECK(t.active);
    CHECK(t.query == L"表格");

    CHECK(!DetectSlashTrigger("https://example.com", 12, false).active);
    CHECK(!DetectSlashTrigger("a/b", 3, false).active);
    CHECK(!DetectSlashTrigger("/", 1, true).active);
    CHECK(!DetectSlashTrigger("/hello world", 12, false).active);
    CHECK(!DetectSlashTrigger("/", 0, false).active);
    // A second `/` after a space restarts the token at the later slash.
    t = DetectSlashTrigger("/a /bg", 6, false);
    CHECK(t.active);
    CHECK(t.slashRel == 3);
    CHECK(t.query == L"bg");
}

TEST("slash filter: matches labels english pinyin initials and keeps group order") {
    CHECK(FilterSlashCommands(L"").size() == SlashCommandCatalog().size());
    CHECK(FilterSlashCommands(L"  ").size() == SlashCommandCatalog().size());

    auto h1 = FilterSlashCommands(L"H1");
    CHECK(h1.size() == 1 && h1[0]->kind == SlashKind::Heading1);
    auto bg = FilterSlashCommands(L"bg");
    CHECK(bg.size() == 1 && bg[0]->kind == SlashKind::Table);
    auto zh = FilterSlashCommands(L"标题");
    CHECK(zh.size() == 3);
    CHECK(zh[0]->kind == SlashKind::Heading1);
    CHECK(zh[2]->kind == SlashKind::Heading3);
    CHECK(FilterSlashCommands(L"不存在的命令xyz123").empty());
    // Catalog stays ordered 基础 -> 常用 for unfiltered queries.
    const auto all = FilterSlashCommands(L"");
    CHECK(wcscmp(all.front()->group, L"基础") == 0);
    CHECK(wcscmp(all.back()->group, L"常用") == 0);
}

TEST("slash insertion: snippets caret offsets selections and block newlines") {
    const auto h2 = BuildSlashInsertion(SlashKind::Heading2, false);
    CHECK(h2.text == "## " && h2.caret == 3);
    const auto h2After = BuildSlashInsertion(SlashKind::Heading2, true);
    CHECK(h2After.text == "\n## " && h2After.caret == 4);

    const auto link = BuildSlashInsertion(SlashKind::Link, false);
    CHECK(link.text == "[文字](url)");
    CHECK(link.text.substr(link.caret, link.selAnchor - link.caret) == "url");

    const auto bold = BuildSlashInsertion(SlashKind::Bold, false);
    CHECK(bold.text.substr(bold.selAnchor, bold.caret - bold.selAnchor) == "粗体");

    const auto code = BuildSlashInsertion(SlashKind::CodeBlock, false);
    CHECK(code.text.substr(code.caret) == "\n```\n");

    // Inline formatting never injects a newline even mid-sentence.
    const auto boldAfter = BuildSlashInsertion(SlashKind::Bold, true);
    CHECK(boldAfter.text == "**粗体**");
}

TEST("slash menu layer: paints Jmark card, navigates, executes and light-dismisses") {
    InstallServices();
    SlashMenuLayer layer;
    layer.SetBounds(wui::Rect{0.0f, 0.0f, 1000.0f, 700.0f});
    layer.SetAnchor(wui::CompositionCaret{120.0f, 120.0f, 24.0f});
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);

    CHECK(layer.Active() && layer.LightDismiss() && !layer.IsModal());
    CHECK(layer.ItemCount() == SlashCommandCatalog().size());

    wui::RecordingPaintContext rec;
    layer.Paint(rec, palette);
    CHECK(Contains(rec.Text(), "输入关键词"));
    CHECK(Contains(rec.Text(), "基础"));
    CHECK(Contains(rec.Text(), "一级标题"));
    CHECK(Contains(rec.Text(), "Enter"));

    // Query filtering replaces placeholder with the live query text.
    layer.SetQuery(L"h1");
    CHECK(layer.ItemCount() == 1);
    CHECK(layer.SelectedKind() == SlashKind::Heading1);
    rec.Clear();
    layer.Paint(rec, palette);
    CHECK(Contains(rec.Text(), "h1"));
    CHECK(!Contains(rec.Text(), "输入关键词"));

    // Keyboard wrap-around, Ctrl chords ignored, Esc dismisses.
    layer.SetQuery(L"");
    CHECK(layer.SelectedIndex() == 0);
    CHECK(layer.OnKeyDown(wui::KeyUp, 0));
    CHECK(layer.SelectedIndex() == static_cast<int>(SlashCommandCatalog().size()) - 1);
    CHECK(!layer.OnKeyDown(wui::KeyReturn, wui::ModCtrl));
    CHECK(layer.Active());
    CHECK(!layer.OnKeyDown('B', wui::ModCtrl));

    SlashKind chosen = SlashKind::Text;
    int selectCalls = 0;
    layer.OnSelect = [&](SlashKind k) { chosen = k; ++selectCalls; };
    layer.SetQuery(L"bg");
    CHECK(layer.OnKeyDown(wui::KeyReturn, 0));
    CHECK(chosen == SlashKind::Table && selectCalls == 1);
    CHECK(!layer.Active());
    // Executing again while inactive is a no-op (host cleans up off-stack).
    CHECK(!layer.ExecuteSelected());
    CHECK(selectCalls == 1);

    // Esc closes without firing a command.
    SlashMenuLayer escLayer;
    escLayer.OnSelect = [&](SlashKind) { ++selectCalls; };
    CHECK(escLayer.OnKeyDown(wui::KeyEscape, 0));
    CHECK(!escLayer.Active() && selectCalls == 1);

    // Clicking outside closes the popup but lets the click through to place caret.
    SlashMenuLayer clickLayer;
    clickLayer.OnSelect = [&](SlashKind) { ++selectCalls; };
    const wui::Rect card = clickLayer.CardRect();
    CHECK(!clickLayer.OnPointerDown({card.x + card.w + 20.0f, card.y}));
    CHECK(!clickLayer.Active());

    // Clicking the second row (index 1 -> 一级标题) executes it and swallows click.
    SlashMenuLayer rowClickLayer;
    SlashKind clicked = SlashKind::Text;
    rowClickLayer.OnSelect = [&](SlashKind k) { clicked = k; };
    const wui::Rect card2 = rowClickLayer.CardRect();
    const float secondRowY = card2.y + SlashMenuLayer::kHeaderH +
                             SlashMenuLayer::kGroupH + SlashMenuLayer::kItemH + 10.0f;
    CHECK(rowClickLayer.OnPointerDown({card2.x + 40.0f, secondRowY}));
    CHECK(clicked == SlashKind::Heading1 && !rowClickLayer.Active());

    // Near the window bottom the card flips above the caret instead of clipping.
    SlashMenuLayer flipLayer;
    flipLayer.SetBounds(wui::Rect{0.0f, 0.0f, 1000.0f, 700.0f});
    flipLayer.SetAnchor(wui::CompositionCaret{100.0f, 660.0f, 24.0f});
    CHECK(flipLayer.CardRect().y + flipLayer.CardRect().h <= 660.0f);

    // Very short / high-DPI client (e.g. 396 DIP tall at 200% scaling): the card
    // compresses its list viewport so the whole card still fits inside bounds.
    SlashMenuLayer shortLayer;
    shortLayer.SetBounds(wui::Rect{0.0f, 0.0f, 630.0f, 396.0f});
    shortLayer.SetAnchor(wui::CompositionCaret{280.0f, 356.0f, 20.0f});
    const wui::Rect shortCard = shortLayer.CardRect();
    CHECK(shortCard.y >= 4.0f - 0.01f);
    CHECK(shortCard.y + shortCard.h <= 396.0f - 4.0f + 0.01f);
    // Scrolling / selection still reaches the last item inside the clipped list.
    shortLayer.OnKeyDown(wui::KeyUp, 0);
    CHECK(shortLayer.SelectedIndex() == static_cast<int>(SlashCommandCatalog().size()) - 1);

    // Italic icon uses real italic text drawing, matching Jmark's italic support.
    SlashMenuLayer italicLayer;
    italicLayer.SetQuery(L"italic");
    wui::RecordingPaintContext italicRec;
    italicLayer.Paint(italicRec, palette);
    CHECK(Contains(italicRec.Text(), "italic=1"));
}

TEST("theme picker hover previews after settle delay and reverts") {
    Theme screenTheme = Theme::Paper;
    {
        ThemePickerLayer picker(Theme::Paper, {120.0f, 60.0f});
        picker.SetBounds({0.0f, 0.0f, 1100.0f, 860.0f});
        picker.OnPreviewTheme = [&](Theme t) { screenTheme = t; };
        for (int i = 0; i < 30; ++i) picker.Tick(0.05f); // finish fly-in entrance

        const wui::Rect sw1 = picker.SwatchRect(1); // kVisibleThemes[1] = EyeCare
        picker.OnPointerMove({sw1.x + sw1.w * 0.5f, sw1.y + sw1.h * 0.5f});
        CHECK(picker.HoveredIndex() == 1); // card visuals react immediately
        CHECK(screenTheme == Theme::Paper); // global colour waits for settle

        // Quick sweep through another card then away must never flash global theme.
        const wui::Rect sw2 = picker.SwatchRect(2);
        picker.OnPointerMove({sw2.x + sw2.w * 0.5f, sw2.y + sw2.h * 0.5f});
        for (int i = 0; i < 2; ++i) picker.Tick(0.03f); // 60ms dwell (< 180ms)
        picker.OnPointerMove({sw1.x + sw1.w * 0.5f, sw1.y + sw1.h * 0.5f});
        for (int i = 0; i < 2; ++i) picker.Tick(0.03f);
        CHECK(screenTheme == Theme::Paper); // never switched during the sweep

        // Settle on sw1 for ~200ms: the editor now previews EyeCare.
        for (int i = 0; i < 6; ++i) picker.Tick(0.03f);
        CHECK(picker.PreviewIndex() == 1);
        CHECK(screenTheme == Theme::EyeCare);
        CHECK(picker.CommittedTheme() == Theme::Paper); // not committed yet

        // Leaving swatches delays reverting slightly, then restores Paper.
        picker.OnPointerMove({-500.0f, -500.0f});
        CHECK(picker.HoveredIndex() == -1);
        CHECK(screenTheme == Theme::EyeCare); // still debounced on leave
        for (int i = 0; i < 6; ++i) picker.Tick(0.03f); // ~180ms -> past 140ms revert delay
        CHECK(picker.PreviewIndex() == -1);
        CHECK(screenTheme == Theme::Paper);
    }
    CHECK(screenTheme == Theme::Paper); // destructor safety net stays on committed
}

TEST("theme picker click commits once and auto-closes after burst") {
    Theme screenTheme = Theme::Paper;
    int commitCalls = 0;
    Theme committedArg = Theme::Paper;
    {
        ThemePickerLayer picker(Theme::Paper, {120.0f, 60.0f});
        picker.SetBounds({0.0f, 0.0f, 1100.0f, 860.0f});
        picker.OnPreviewTheme = [&](Theme t) { screenTheme = t; };
        picker.OnCommitTheme = [&](Theme t) {
            ++commitCalls;
            committedArg = t;
            screenTheme = t;
        };
        for (int i = 0; i < 20; ++i) picker.Tick(0.05f);

        const wui::Rect r3 = picker.SwatchRect(3); // Bloom
        CHECK(picker.OnPointerDown({r3.x + r3.w * 0.5f, r3.y + 40.0f}));
        CHECK(commitCalls == 1 && committedArg == Theme::Bloom);
        CHECK(picker.CommittedTheme() == Theme::Bloom);
        CHECK(screenTheme == Theme::Bloom);
        // Still open briefly so the celebration burst is visible.
        CHECK(picker.Active());

        for (int i = 0; i < 50; ++i) picker.Tick(0.016f); // ~0.80 s of real frames
        CHECK(!picker.Active());
        picker.OnPointerDown({r3.x + 10.0f, r3.y + 10.0f}); // inactive: ignored
        CHECK(commitCalls == 1);
    }
    CHECK(screenTheme == Theme::Bloom); // never rolls back a committed choice
}

TEST("theme picker escape and outside click restore preview") {
    // Escape reverts the live theme without committing.
    Theme screenA = Theme::Paper;
    int commitsA = 0;
    {
        ThemePickerLayer picker(Theme::Paper, {120.0f, 60.0f});
        picker.SetBounds({0.0f, 0.0f, 1100.0f, 860.0f});
        picker.OnPreviewTheme = [&](Theme t) { screenA = t; };
        picker.OnCommitTheme = [&](Theme) { ++commitsA; };
        const wui::Rect r6 = picker.SwatchRect(6); // Dark
        picker.OnPointerMove({r6.x + 30.0f, r6.y + 30.0f});
        for (int i = 0; i < 6; ++i) picker.Tick(0.04f); // wait out hover settle delay
        CHECK(screenA == Theme::Dark);
        CHECK(picker.OnKeyDown(wui::KeyEscape, 0));
        CHECK(!picker.Active() && commitsA == 0);
        CHECK(screenA == Theme::Paper);
    }
    CHECK(screenA == Theme::Paper);

    // Click outside the panel light-dismisses and restores.
    Theme screenB = Theme::Paper;
    {
        ThemePickerLayer picker(Theme::Paper, {120.0f, 60.0f});
        picker.SetBounds({0.0f, 0.0f, 1100.0f, 860.0f});
        picker.OnPreviewTheme = [&](Theme t) { screenB = t; };
        const wui::Rect r2 = picker.SwatchRect(2); // Neon
        picker.OnPointerMove({r2.x + 30.0f, r2.y + 30.0f});
        for (int i = 0; i < 6; ++i) picker.Tick(0.04f);
        CHECK(screenB == Theme::Neon);
        CHECK(picker.OnPointerDown({4.0f, 4.0f}));
        CHECK(!picker.Active() && screenB == Theme::Paper);
    }
}

TEST("theme picker keyboard navigation and painted particles") {
    Theme screenTheme = Theme::Paper;
    ThemePickerLayer picker(Theme::Paper, {120.0f, 60.0f});
    picker.SetBounds({0.0f, 0.0f, 1000.0f, 780.0f});
    picker.OnPreviewTheme = [&](Theme t) { screenTheme = t; };
    picker.OnCommitTheme = [&](Theme t) { screenTheme = t; };

    // One horizontal row of 7 evenly spaced cards inside the stage rect.
    const wui::Rect panel = picker.PanelRect();
    for (size_t i = 0; i < 7; ++i) {
        const wui::Rect r = picker.SwatchRect(i);
        CHECK(r.x >= panel.x && r.Right() <= panel.Right() + 0.01f);
        CHECK(r.y >= panel.y && r.Bottom() <= panel.Bottom() + 0.01f);
        if (i > 0) {
            CHECK(std::fabs(r.y - picker.SwatchRect(i - 1).y) < 0.01f); // single row
            CHECK(r.x > picker.SwatchRect(i - 1).Right());              // left to right
        }
    }

    for (int i = 0; i < 20; ++i) picker.Tick(0.04f); // fly-in settles
    CHECK(picker.OnKeyDown(wui::KeyRight, 0)); // keyFocus 0 -> 1 (EyeCare)
    CHECK(screenTheme == Theme::Paper); // debounced until key hold settles
    for (int i = 0; i < 6; ++i) picker.Tick(0.04f); // ~240ms settle delay
    CHECK(picker.PreviewIndex() == 1 && screenTheme == Theme::EyeCare);
    for (int i = 0; i < 25; ++i) picker.Tick(0.04f); // spring settle + sparks

    wui::RecordingPaintContext rec;
    picker.Paint(rec, MakeThemePalette(screenTheme));
    CHECK(rec.OpCount() > 120); // card surfaces, hairlines and sample text painted
    CHECK(Contains(rec.Text(), "素白"));

    CHECK(picker.OnKeyDown(wui::KeyReturn, 0)); // commit EyeCare
    CHECK(picker.CommittedTheme() == Theme::EyeCare);

    // Narrow/short windows keep the single 7-card row inside the window bounds.
    for (wui::Size sz : {wui::Size{640.0f, 620.0f}, wui::Size{550.0f, 380.0f}}) {
        picker.SetBounds({0.0f, 0.0f, sz.w, sz.h});
        const wui::Rect pr = picker.PanelRect();
        CHECK(pr.x >= 0.0f && pr.y >= 0.0f);
        CHECK(pr.Right() <= sz.w + 0.01f);
        CHECK(pr.Bottom() <= sz.h + 0.01f);
        for (size_t i = 0; i < 7; ++i) {
            const wui::Rect r = picker.SwatchRect(i);
            CHECK(r.x >= 0.0f && r.Right() <= sz.w + 0.01f);
            CHECK(r.y >= 0.0f && r.Bottom() <= sz.h + 0.01f);
            CHECK(r.y >= pr.y - 0.01f && r.Bottom() <= pr.Bottom() + 0.01f);
        }
    }
}

TEST("theme picker idles without repainting once settled") {
    ThemePickerLayer picker(Theme::Paper, {120.0f, 60.0f});
    picker.SetBounds({0.0f, 0.0f, 1100.0f, 860.0f});
    CHECK(picker.NeedsAnimation()); // entrance still running
    for (int i = 0; i < 40; ++i) picker.Tick(0.03f); // ~1.2s: entrance done
    CHECK(!picker.NeedsAnimation()); // idle open picker requests no frames

    const wui::Rect r4 = picker.SwatchRect(4);
    picker.OnPointerMove({r4.x + r4.w * 0.5f, r4.y + r4.h * 0.5f});
    CHECK(picker.NeedsAnimation()); // hover spring + dot ripple
    for (int i = 0; i < 30; ++i) picker.Tick(0.1f); // 3s: spring settled, dots at rest
    CHECK(!picker.NeedsAnimation());

    picker.OnPointerMove({-500.0f, -500.0f});
    CHECK(picker.NeedsAnimation()); // card settling back down + debounce revert
    for (int i = 0; i < 15; ++i) picker.Tick(0.1f);
    CHECK(!picker.NeedsAnimation());
}

TEST("parser: indented lines under a list item stay paragraphs, not code") {
    // A list item's content column is its marker width plus indentation; four
    // leading spaces there are ordinary indentation (CommonMark), not an
    // indented code block. The real-world spec document wrote its circled
    // sub-items this way and every line turned into an empty code box.
    auto state = MakeState(
        "- **触发条件**：\n"
        "\n"
        "    ① 车辆KL15 ON\n"
        "\n"
        "    ② 驾驶员操作\n");
    CHECK(!HasBlock(*state, BlockKind::Code));
    size_t paragraphs = 0;
    for (const auto& b : state->doc.blocks) {
        if (b.kind == BlockKind::Paragraph) ++paragraphs;
    }
    CHECK_EQ(paragraphs, 2u);

    // Four columns beyond the list content column are still code.
    auto deeper = MakeState("- item\n\n      code line\n");
    CHECK(HasBlock(*deeper, BlockKind::Code));

    // Top-level four-space indentation keeps working as an indented code block.
    auto top = MakeState("前文\n\n    缩进代码\n");
    CHECK(HasBlock(*top, BlockKind::Code));
    const Block* code = FirstBlock(*top, BlockKind::Code);
    CHECK(code != nullptr);
    if (code) CHECK(!code->fenced);
}

TEST("parser: consecutive indented code lines form one block") {
    auto state = MakeState(
        "    第一行\n"
        "    第二行\n"
        "\n"
        "    第三行\n"
        "\n"
        "正文\n");
    size_t codeBlocks = 0;
    for (const auto& b : state->doc.blocks) {
        if (b.kind == BlockKind::Code) ++codeBlocks;
    }
    // Three indented lines with an inner blank line are a single indented
    // code block; the trailing blank line belongs to the following paragraph.
    CHECK_EQ(codeBlocks, 1u);
    const Block* code = FirstBlock(*state, BlockKind::Code);
    CHECK(code != nullptr);
    if (code) {
        CHECK_EQ(code->lineBegin, 0u);
        CHECK_EQ(code->lineEnd, 4u);
        CHECK(!code->fenced);
    }
}

TEST("preview render: indented code blocks paint every source line") {
    InstallServices();
    auto state = MakeState(
        "前文\n"
        "\n"
        "    第一行缩进代码\n"
        "\n"
        "    second line\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 900.0f});
    preview.ForceLayout(wui::Size{640.0f, 900.0f});
    wui::RecordingPaintContext recorder;
    const wui::ThemePalette palette = MakeThemePalette(kDefaultTheme);
    preview.PaintTree(recorder, palette);
    const std::string& ops = recorder.Text();
    // Single-line indented blocks used to skip their only line and paint an
    // empty grey box; multi-line blocks dropped the first line.
    CHECK(Contains(ops, "第一行缩进代码"));
    CHECK(Contains(ops, "second")); // drawn as its own highlighted token
    CHECK(!Contains(ops, "纯文本")); // no fence to rewrite: no language pill
}

TEST("parser: blocks inside a list item inherit the list nesting level") {
    auto state = MakeState(
        "- item\n"
        "\n"
        "      code inside\n"
        "\n"
        "  - nested\n"
        "\n"
        "        nested code\n");
    const Block* outer = nullptr;
    const Block* inner = nullptr;
    for (const auto& b : state->doc.blocks) {
        if (b.kind != BlockKind::Code) continue;
        if (!outer) outer = &b;
        else if (!inner) inner = &b;
    }
    CHECK(outer != nullptr);
    CHECK(inner != nullptr);
    if (outer) {
        CHECK_EQ(outer->listCol, 2);
        CHECK_EQ(outer->listLevel, 0);
    }
    if (inner) {
        CHECK_EQ(inner->listCol, 4);
        CHECK_EQ(inner->listLevel, 1);
    }
}

TEST("preview render: code block inside a list aligns with the item text") {
    InstallServices();
    // A code block indented past a list item's content column used to paint
    // flush with the left margin instead of under the item text.
    auto state = MakeState(
        "- item\n"
        "\n"
        "    ① sub\n"
        "\n"
        "      code inside\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 900.0f});
    preview.ForceLayout(wui::Size{640.0f, 900.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    const std::string& ops = recorder.Text();

    // The recorder writes each text op as `text "<utf8>" x y w h ...`.
    auto textX = [&](const std::string& needle, bool& found) -> float {
        found = false;
        std::istringstream in(ops);
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("text \"", 0) != 0) continue;
            const size_t close = line.find('"', 6);
            if (close == std::string::npos || close < 6 + needle.size()) continue;
            if (line.compare(6, needle.size(), needle) != 0) continue;
            std::istringstream rest(line.substr(close + 1));
            float x = 0.0f;
            rest >> x;
            found = true;
            return x;
        }
        return 0.0f;
    };
    bool ok = false;
    const float itemX = textX("item", ok);
    CHECK(ok);
    const float subX = textX("①", ok);
    CHECK(ok);
    const float codeX = textX("code", ok);
    CHECK(ok);
    // The item text sits after the 22 DIP marker gutter; the paragraph and the
    // code block inside the item start at that same column.
    CHECK_NEAR(subX, itemX, 1.0f);
    CHECK(codeX >= itemX - 1.0f);
    CHECK(codeX <= itemX + 12.0f);
}

TEST("preview render: single tildes and product @ stay literal in prose") {
    InstallServices();
    auto state = MakeState(
        "渲染链路：LVDS/MIPI-DSI→TFT/OLED@60fps输出，"
        "[VID 2.5~15m/FOV 7~75寸等效]\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 1400.0f, 400.0f});
    preview.ForceLayout(wui::Size{1400.0f, 400.0f});
    wui::RecordingPaintContext recorder;
    preview.PaintTree(recorder, MakeThemePalette(kDefaultTheme));
    const std::string& ops = recorder.Text();
    // Both used to be mangled: the pair of single tildes became a strike span
    // that ate the markers, and "OLED@60fps" became a mailto link.
    CHECK(Contains(ops, "2.5~15m/FOV 7~75"));
    CHECK(Contains(ops, "OLED@60fps"));
}

// ===========================================================================
// 9. Long-document resilience: bounded parsing, rendering and persistence
// ===========================================================================

TEST("table: preview parsing caps pathological column counts") {
    std::string md = "|";
    std::string delim = "|";
    std::string row = "|";
    for (int c = 0; c < 400; ++c) {
        md += " h" + std::to_string(c) + " |";
        delim += " --- |";
        row += " c" + std::to_string(c) + " |";
    }
    md += "\n" + delim + "\n" + row + "\n";

    // Default parsing (used by the table editor) stays uncapped.
    const TableData full = ParseTable(md);
    CHECK_EQ(full.header.size(), 400u);
    CHECK_EQ(full.align.size(), 400u);
    CHECK_EQ(full.rows.size(), 1u);
    if (!full.rows.empty()) CHECK_EQ(full.rows[0].size(), 400u);

    // Preview parsing passes an upper bound so thousands of pipes in one row
    // cannot allocate an unbounded cell grid.
    const TableData capped = ParseTable(md, 128);
    CHECK_EQ(capped.header.size(), 128u);
    CHECK_EQ(capped.align.size(), 128u);
    CHECK_EQ(capped.rows.size(), 1u);
    if (!capped.rows.empty()) {
        CHECK_EQ(capped.rows[0].size(), 128u);
        CHECK_EQ(capped.header[0], std::wstring(L"h0"));
        CHECK_EQ(capped.header[127], std::wstring(L"h127"));
    }
    // A smaller cap than the row width still returns exactly the cap.
    const TableData four = ParseTable("| a | b | c | d | e |\n| --- | --- | --- | --- | --- |\n| 1 | 2 | 3 | 4 | 5 |\n", 4);
    CHECK_EQ(four.header.size(), 4u);
    CHECK_EQ(four.rows.size(), 1u);
    if (!four.rows.empty()) CHECK_EQ(four.rows[0].size(), 4u);
}

TEST("parser: long indented code runs with blank lines stay one block") {
    // Alternating code and blank lines used to make each continuation line
    // look ahead across the rest of the run (O(N^2)). Thousands of lines must
    // still form a single indented code block ending right before the prose.
    std::string md;
    constexpr size_t kCodeLines = 4000;
    md.reserve(kCodeLines * 16);
    for (size_t i = 0; i < kCodeLines; ++i) {
        md += "    code ";
        md += std::to_string(i);
        md += "\n\n";
    }
    md += "tail paragraph\n";
    auto state = MakeState(md);
    size_t blocks = 0;
    const Block* code = nullptr;
    for (const auto& b : state->doc.blocks) {
        if (b.kind == BlockKind::Code) {
            ++blocks;
            if (!code) code = &b;
        }
    }
    CHECK_EQ(blocks, 1u);
    CHECK(code != nullptr);
    if (code) {
        CHECK(!code->fenced);
        CHECK_EQ(code->lineBegin, 0u);
        // The trailing blank line before the paragraph belongs to the gap, not
        // the code block.
        CHECK_EQ(code->lineEnd, kCodeLines * 2 - 1);
    }
}

TEST("mermaid: gantt clamps huge durations and date spans") {
    const std::string src =
        "gantt\n"
        "    dateFormat YYYY-MM-DD\n"
        "    section S\n"
        "    Long :a, 2026-01-01, 1000000000d\n"
        "    Next :b, after a, 50000w\n"
        "    Tiny :c, 2020-01-01, 1d\n"
        "    Overflow : 99999999999999999999d\n";
    MermaidGraph graph = ParseMermaid(src);
    CHECK(graph.valid);
    CHECK(graph.kind == MermaidKind::Gantt);
    CHECK_EQ(graph.ganttTasks.size(), 4u);
    if (graph.ganttTasks.size() == 4u) {
        const auto& tasks = graph.ganttTasks;
        CHECK(tasks[0].durationDays == 36600);
        CHECK(tasks[1].durationDays == 36600);
        // An overflowing numeric token is ignored as a duration rather than
        // wrapping to a negative or huge value; the task keeps the default.
        CHECK(tasks[3].durationDays == 1);
        for (const auto& task : tasks) {
            CHECK(task.durationDays >= 0);
            CHECK(task.durationDays <= 36600);
            CHECK(task.startDay >= 0);
            CHECK(task.startDay <= 36600);
        }
    }
    CHECK(graph.ganttDays > 0);
    CHECK(graph.ganttDays <= 36600);

    LayoutMermaid(graph, 600.0f, nullptr);
    CHECK(graph.width > 0.0f);
    CHECK(graph.height > 0.0f);
    wui::RecordingPaintContext recorder;
    const float painted = PaintMermaid(
        recorder, graph, wui::Rect{0.0f, 0.0f, graph.width, graph.height},
        DiagramDesignLightStyle());
    CHECK(painted > 0.0f);
    // Tick/grid loops step over the clamped span instead of drawing one
    // operation per day (36,600 days would otherwise flood one paint).
    const std::string& ops = recorder.Text();
    const size_t lines = static_cast<size_t>(std::count(ops.begin(), ops.end(), '\n'));
    CHECK(lines > 0u);
    CHECK(lines < 5000u);
}

TEST("inline: deeply nested and marker-heavy text parses without crashing") {
    std::string nested;
    nested.append(256, '[');
    nested += "x";
    for (int i = 0; i < 256; ++i) nested += "](u)";
    const auto deep = ParseInline(nested);
    std::wstring deepText;
    for (const auto& span : deep) deepText += span.text;
    CHECK(Contains(wui::WideToUtf8(deepText), "x"));
    CHECK(!deep.empty());

    std::string wild;
    for (int i = 0; i < 3000; ++i) wild += "*a ";
    const auto markers = ParseInline(wild);
    std::wstring markerText;
    for (const auto& span : markers) markerText += span.text;
    CHECK(markerText.find(L'a') != std::wstring::npos);
    CHECK(markers.size() < wild.size() + 16);
}

TEST("math: deeply nested formula falls back to bounded text rendering") {
    std::wstring deep;
    deep.append(3000, L'{');
    deep += L"x";
    deep.append(3000, L'}');
    wui::RecordingPaintContext rec;
    PaintMath(rec, deep, wui::Rect{0.0f, 0.0f, 400.0f, 60.0f},
              wui::Color{0, 0, 0, 1}, 20.0f, true);
    CHECK(!rec.Text().empty());
    CHECK(Contains(rec.Text(), "text "));
    CHECK(Contains(rec.Text(), "x"));
}

TEST("preview: huge code block paints only visible lines but measures full height") {
    InstallServices();
    std::string md = "```\n";
    for (int i = 0; i < 2000; ++i) {
        md += "AA";
        std::string num = std::to_string(i);
        md += std::string(4 - num.size(), '0') + num + "\n";
    }
    md += "```\n";
    auto state = MakeState(md);
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 400.0f});
    preview.ForceLayout(wui::Size{640.0f, 400.0f});
    wui::RecordingPaintContext rec;
    preview.PaintTree(rec, MakeThemePalette(kDefaultTheme));
    const std::string& ops = rec.Text();
    CHECK(Contains(ops, "AA0000"));
    CHECK(!Contains(ops, "AA1999"));

    // Printing measures the whole block even though interactive paint only
    // constructs visible source lines.
    preview.SetPrintBounds(wui::Rect{0.0f, 0.0f, 794.0f, 1123.0f});
    const auto spans = preview.MeasurePrintSpans(MakeGoldPrintPalette());
    float bottom = 0.0f;
    for (const auto& span : spans) bottom = std::max(bottom, span.bottom);
    CHECK(bottom > 30000.0f);
}

TEST("preview: 30000-line code block lays out within a frame budget") {
    InstallServices();
    std::string md = "```cpp\n";
    for (int i = 0; i < 30000; ++i) {
        md += "// line " + std::to_string(i) +
              " pad pad pad pad pad pad 0123456789abcdefghijklmnopqrstuvwxyz\n";
    }
    md += "```\n";
    auto state = MakeState(md);
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 900.0f, 700.0f});
    preview.ForceLayout(wui::Size{900.0f, 700.0f});
    wui::RecordingPaintContext rec;
    const auto t0 = std::chrono::steady_clock::now();
    preview.PaintTree(rec, MakeThemePalette(kDefaultTheme));
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ms < 800.0);
    const std::string& ops = rec.Text();
    CHECK(Contains(ops, "// line 0"));
    CHECK(!Contains(ops, "// line 29999"));
}

TEST("preview: pathological single code line is capped and paint stays bounded") {
    InstallServices();
    std::string md = "```\n";
    md.append(300000, 'x');
    md += "\n```\n";
    auto state = MakeState(md);
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 400.0f});
    preview.ForceLayout(wui::Size{640.0f, 400.0f});
    wui::RecordingPaintContext rec;
    preview.PaintTree(rec, MakeThemePalette(kDefaultTheme));
    const std::string& ops = rec.Text();
    CHECK(!ops.empty());
    // Only viewport rows are emitted, not every wrapped chunk of the line.
    CHECK(ops.size() < 2u * 1024u * 1024u);
}

TEST("draft: streaming JSON writer matches QuoteJson escaping across chunks") {
    std::string original = "line1\nline2\r\n\t\"quote\" \\ slash \x01 ctrl\n";
    original += "\xE4\xB8\xAD\xE6\x96\x87 UTF-8\n";
    for (int i = 0; i < 300; ++i) {
        original += "chunk filler \"" + std::to_string(i) + "\" \\\n";
    }
    TextBuffer buffer;
    buffer.Assign(original);
    const auto snapshot = buffer.Snapshot();
    CHECK(snapshot != nullptr);
    if (!snapshot) return;

    std::ostringstream out;
    const std::wstring path = L"C:\\docs\\a\"b\\note.md";
    const std::wstring name = L"note\t\"x\".md";
    WriteDraftJson(out, path, name, *snapshot, true, 123456, 789);
    const std::string json = out.str();

    // The streamed JSON is exactly what QuoteJson would have produced for the
    // same fields, just without building the quoted copy in memory.
    std::string expected = "{\n  \"path\": " + QuoteJson(wui::WideToUtf8(path)) +
        ",\n  \"name\": " + QuoteJson(wui::WideToUtf8(name)) +
        ",\n  \"content\": ";
    // Verify via the parser below; this checks the non-content prefix too.
    CHECK(json.rfind(expected, 0) == 0);

    const JsonValue root = ParseJson(json);
    const JsonValue* content = root.Find("content");
    CHECK(content != nullptr);
    if (content) {
        CHECK(content->kind == JsonValue::Kind::String);
        CHECK_EQ(content->text, original);
    }
    CHECK(root.StringOr("path") == wui::WideToUtf8(path));
    CHECK(root.StringOr("name") == wui::WideToUtf8(name));
    CHECK(root.BoolOr("dirty") == true);
    CHECK_NEAR(root.NumberOr("mtime"), 123456.0, 0.01);
    CHECK_NEAR(root.NumberOr("at"), 789.0, 0.01);
}

TEST("preview: unordered list Enter continues, Backspace nests and switches bullet") {
    InstallServices();
    auto state = MakeState("");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    const auto type = [&](const char* text) {
        for (char c : std::string(text)) {
            CHECK(preview.OnChar(static_cast<wchar_t>(static_cast<unsigned char>(c))));
        }
    };
    const auto text = [&]() { return state->buffer.Slice(0, state->buffer.Size()); };

    type("- ");
    type("A");
    CHECK_EQ(text(), std::string("- A"));

    CHECK(preview.OnKeyDown(wui::KeyReturn, 0));
    CHECK_EQ(text(), std::string("- A\n- "));
    CHECK_EQ(state->caret, state->buffer.LineEnd(1));

    // Backspace drops the marker but leaves the caret one level below the item.
    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(text(), std::string("- A\n  "));
    CHECK_EQ(state->caret, state->buffer.LineEnd(1));

    // Typing a bullet there creates a nested item with the next bullet symbol.
    type("- ");
    CHECK_EQ(text(), std::string("- A\n  - "));
    type("B");
    CHECK(preview.OnKeyDown(wui::KeyReturn, 0));
    CHECK_EQ(text(), std::string("- A\n  - B\n  - "));

    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(text(), std::string("- A\n  - B\n    "));
    type("- ");
    CHECK_EQ(text(), std::string("- A\n  - B\n    - "));
    type("C");

    state->ParseBudget(100, 10.0);
    wui::RecordingPaintContext rec;
    preview.PaintTree(rec, MakeThemePalette(kDefaultTheme));
    CHECK(Contains(rec.Text(), wui::WideToUtf8(L"•")));
    CHECK(Contains(rec.Text(), wui::WideToUtf8(L"◦")));
    CHECK(Contains(rec.Text(), wui::WideToUtf8(L"▪")));
}

TEST("preview: ordered list auto-increments and exits on empty Enter") {
    InstallServices();
    auto state = MakeState("1. 一");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    state->caret = state->buffer.LineEnd(0);
    const auto type = [&](const char* text) {
        for (char c : std::string(text)) {
            CHECK(preview.OnChar(static_cast<wchar_t>(static_cast<unsigned char>(c))));
        }
    };
    const auto text = [&]() { return state->buffer.Slice(0, state->buffer.Size()); };

    CHECK(preview.OnKeyDown(wui::KeyReturn, 0));
    CHECK_EQ(text(), std::string("1. 一\n2. "));
    preview.CommitComposition(L"二");
    CHECK(preview.OnKeyDown(wui::KeyReturn, 0));
    CHECK_EQ(text(), std::string("1. 一\n2. 二\n3. "));

    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(text(), std::string("1. 一\n2. 二\n   "));
    type("1. ");
    CHECK_EQ(text(), std::string("1. 一\n2. 二\n   1. "));
    preview.CommitComposition(L"子");
    CHECK(preview.OnKeyDown(wui::KeyReturn, 0));
    CHECK_EQ(text(), std::string("1. 一\n2. 二\n   1. 子\n   2. "));

    // Enter on an empty item leaves an empty paragraph instead of a marker.
    CHECK(preview.OnKeyDown(wui::KeyReturn, 0));
    CHECK_EQ(text(), std::string("1. 一\n2. 二\n   1. 子\n"));
    CHECK_EQ(state->caret, state->buffer.LineStart(3));
    CHECK_EQ(state->buffer.Line(3), std::string());
}

TEST("preview: Ctrl+[ and Tab move list levels and exit the list") {
    InstallServices();
    auto state = MakeState("- a\n  - b\n");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    state->caret = state->buffer.LineStart(1) + 4;
    const auto text = [&]() { return state->buffer.Slice(0, state->buffer.Size()); };

    CHECK(preview.OnKeyDown(0xDB, wui::ModCtrl)); // Ctrl+[
    CHECK_EQ(text(), std::string("- a\n- b\n"));
    CHECK_EQ(state->caret, state->buffer.LineStart(1) + 2);

    CHECK(preview.OnKeyDown(0xDB, wui::ModCtrl)); // exit top-level list
    CHECK_EQ(text(), std::string("- a\nb\n"));
    CHECK_EQ(state->caret, state->buffer.LineStart(1));

    state->Undo();
    CHECK_EQ(text(), std::string("- a\n- b\n"));
    state->Undo();
    CHECK_EQ(text(), std::string("- a\n  - b\n"));

    state->caret = state->buffer.LineStart(1) + 4;
    CHECK(preview.OnKeyDown(wui::KeyTab, 0));
    CHECK_EQ(text(), std::string("- a\n    - b\n"));
    CHECK(preview.OnKeyDown(wui::KeyTab, wui::ModShift));
    CHECK_EQ(text(), std::string("- a\n  - b\n"));

    // Source-mode Ctrl+[ also exits a top-level list item.
    state->mode = Mode::Source;
    state->caret = state->buffer.LineStart(0) + 2;
    state->ApplyFormat(FormatCommand::Outdent);
    CHECK_EQ(text(), std::string("a\n  - b\n"));
}

TEST("preview: second Backspace on an empty indented list line rejoins the item") {
    InstallServices();
    auto state = MakeState("");
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    preview.ForceLayout(wui::Size{640.0f, 700.0f});
    preview.SetFocused(true);
    {
        wui::RecordingPaintContext warm;
        preview.PaintTree(warm, MakeThemePalette(kDefaultTheme));
    }
    const auto type = [&](const char* text) {
        for (char c : std::string(text)) {
            CHECK(preview.OnChar(static_cast<wchar_t>(static_cast<unsigned char>(c))));
        }
    };
    const auto text = [&]() { return state->buffer.Slice(0, state->buffer.Size()); };
    const auto paint = [&]() {
        state->ParseBudget(100, 10.0);
        wui::RecordingPaintContext frame;
        preview.PaintTree(frame, MakeThemePalette(kDefaultTheme));
    };

    // Enter on an empty item exits the list at the leftmost of the current
    // line, not on the next line.
    type("- ");
    CHECK(preview.OnKeyDown(wui::KeyReturn, 0));
    CHECK_EQ(text(), std::string());
    CHECK_EQ(state->caret, 0u);
    paint();
    const float leftmostX = preview.ImeCaret().x;

    type("- ");
    type("12345");
    CHECK(preview.OnKeyDown(wui::KeyReturn, 0));
    CHECK_EQ(text(), std::string("- 12345\n- "));
    paint();
    const float textColumnX = preview.ImeCaret().x;
    CHECK(textColumnX > leftmostX + 15.0f);

    // First Backspace drops the marker and keeps the caret aligned with "1".
    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(text(), std::string("- 12345\n  "));
    CHECK_EQ(state->caret, state->buffer.LineEnd(1));
    paint();
    CHECK_NEAR(preview.ImeCaret().x, textColumnX, 1.0f);

    // Second Backspace removes the empty indented line and returns to the
    // end of the previous list item in one step.
    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(text(), std::string("- 12345"));
    CHECK_EQ(state->caret, state->buffer.LineEnd(0));
    paint();
    CHECK(preview.ImeCaret().x > textColumnX + 15.0f);

    // With a following item the empty line is removed without joining texts.
    state->SetText("- 12345\n  \n- next");
    state->caret = state->buffer.LineEnd(1);
    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(text(), std::string("- 12345\n- next"));
    CHECK_EQ(state->caret, state->buffer.LineEnd(0));

    // Even if the caret is partway through the indentation, one Backspace
    // removes the whole empty line instead of eating spaces one by one.
    state->SetText("- 12345\n  ");
    state->caret = state->buffer.LineStart(1) + 1;
    CHECK(preview.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(text(), std::string("- 12345"));
    CHECK_EQ(state->caret, state->buffer.LineEnd(0));

    // Ctrl+[ on the empty indented line outdents it to an empty paragraph.
    state->SetText("- 12345\n  ");
    state->caret = state->buffer.LineEnd(1);
    CHECK(preview.OnKeyDown(0xDB, wui::ModCtrl));
    CHECK_EQ(text(), std::string("- 12345\n"));
    CHECK_EQ(state->caret, state->buffer.LineStart(1));

    // Source pane follows the same rules.
    state->SetText("- ");
    state->caret = state->buffer.Size();
    SourceEditorWidget editor(state);
    editor.Arrange(wui::Rect{0.0f, 0.0f, 640.0f, 700.0f});
    const auto typeInEditor = [&](const char* s) {
        for (char c : std::string(s)) {
            CHECK(editor.OnChar(static_cast<wchar_t>(static_cast<unsigned char>(c))));
        }
    };
    typeInEditor("12345");
    CHECK(editor.OnKeyDown(wui::KeyReturn, 0));
    CHECK_EQ(text(), std::string("- 12345\n- "));
    CHECK(editor.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(text(), std::string("- 12345\n  "));
    CHECK(editor.OnKeyDown(wui::KeyBack, 0));
    CHECK_EQ(text(), std::string("- 12345"));
    CHECK_EQ(state->caret, state->buffer.LineEnd(0));
}

TEST("preview: scrolling to the end of a large document paints the last blocks") {
    InstallServices();
    std::string md;
    for (int i = 0; i < 40; ++i) {
        const std::string n = std::to_string(i);
        md += "## Section " + n + "\n";
        md += "Paragraph " + n +
              " with **bold**, *italic*, `code` and [link](https://example.com/" + n +
              ") and 中文内容 padding to stress inline layout.\n";
        md += "- item A\n- item B\n";
        md += "```cpp\nint value = " + n + ";\n```\n";
        md += "| col1 | col2 | col3 |\n| --- | --- | --- |\n| a | b | c |\n";
        md += "> quoted line " + n + "\n";
    }
    auto state = MakeState(md);
    while (!state->parser->Done()) state->ParseBudget(size_t{1} << 20, 100.0);
    state->mode = Mode::Preview;
    state->showWelcome = false;
    PreviewWidget preview(state);
    preview.Arrange(wui::Rect{0.0f, 0.0f, 900.0f, 700.0f});
    preview.ForceLayout(wui::Size{900.0f, 700.0f});
    preview.SetFocused(true);
    // Scrollbar bottom uses the parser's estimated total before any of these
    // rows have been measured by PaintBlock.
    state->previewScroll = state->rows.Total() + 10.0f - 700.0f;
    const float initialScroll = state->previewScroll;
    std::string lastOps;
    float prevScroll = -1.0f;
    float prevTotal = -1.0f;
    for (int pass = 0; pass < 8; ++pass) {
        wui::RecordingPaintContext rec;
        preview.PaintTree(rec, MakeThemePalette(kDefaultTheme));
        lastOps = rec.Text();
        const float scroll = state->previewScroll;
        const float total = state->rows.Total();
        if (pass > 0 && std::abs(scroll - prevScroll) < 0.5f &&
            std::abs(total - prevTotal) < 0.5f) break;
        prevScroll = scroll;
        prevTotal = total;
    }
    // Measured heights replace the estimates; re-pinning the bottom must bring
    // the last section, paragraph and quote into the viewport.
    CHECK(state->previewScroll > initialScroll);
    CHECK(std::abs(state->previewScroll -
                   (state->rows.Total() + 10.0f - 700.0f)) < 2.0f);
    CHECK(Contains(lastOps, "Section 39"));
    CHECK(Contains(lastOps, "Paragraph 39 with"));
    CHECK(Contains(lastOps, "quoted line 39"));
}

// ---------------------------------------------------------------------------
// DOCX 导出（无头）：直接检查生成的 OPC 包与 WordprocessingML。
// ---------------------------------------------------------------------------

// 从 store（不压缩）ZIP 字节里取出一个部件。
std::string ExtractZipEntry(const std::string& zip, const std::string& name) {
    const size_t n = zip.size();
    if (n < 22) return {};
    // 从尾部找 EOCD 签名
    size_t eocd = std::string::npos;
    for (size_t i = n - 22;; --i) {
        if (zip[i] == 'P' && zip[i + 1] == 'K' && zip[i + 2] == 5 && zip[i + 3] == 6) {
            eocd = i;
            break;
        }
        if (i == 0 || n - i > 66000) break;
    }
    if (eocd == std::string::npos) return {};
    const auto u16 = [&](size_t at) {
        return static_cast<uint16_t>(static_cast<unsigned char>(zip[at]) |
                                     (static_cast<unsigned char>(zip[at + 1]) << 8));
    };
    const auto u32 = [&](size_t at) {
        uint32_t v = 0;
        for (int k = 3; k >= 0; --k) {
            v = (v << 8) | static_cast<unsigned char>(zip[at + k]);
        }
        return v;
    };
    const uint16_t entryCount = u16(eocd + 10);
    const uint32_t directoryOffset = u32(eocd + 16);
    size_t p = directoryOffset;
    for (uint16_t e = 0; e < entryCount;
         ++e, p += 46 + u16(p + 28) + u16(p + 30) + u16(p + 32)) {
        if (p + 46 > n || zip[p] != 'P' || zip[p + 1] != 'K') return {};
        const uint16_t nameLen = u16(p + 28);
        const std::string entryName = zip.substr(p + 46, nameLen);
        if (entryName != name) continue;
        const uint32_t localOffset = u32(p + 42);
        if (localOffset + 30 > n) return {};
        const uint16_t extraLen = u16(localOffset + 28);
        const uint32_t size = u32(p + 24);
        const size_t dataAt = localOffset + 30 + nameLen + extraLen;
        if (dataAt + size > n) return {};
        return zip.substr(dataAt, size);
    }
    return {};
}

std::string ExportDocxToString(const std::string& markdown) {
    const auto state = MakeState(markdown);
    const fs::path target = fs::temp_directory_path() /
                            ("jmark_docx_test_" +
                             std::to_string(GetCurrentProcessId()) + ".docx");
    std::wstring error;
    const bool ok = ExportDocxFile(state, target.wstring(), {}, &error);
    if (!ok) {
        CHECK_EQ(error, std::wstring(L""));
        return {};
    }
    std::string bytes;
    {
        std::ifstream in(target, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        bytes = ss.str();
    }
    std::error_code ec;
    fs::remove(target, ec);
    return bytes;
}

TEST("docx: headings, inline styles and lists map to WordprocessingML") {
    const std::string zip = ExportDocxToString(
        "# Title\n\nBody with **bold**, *italic*, ~~strike~~, `code`, ==mark== and "
        "[a link](https://example.com).\n\n- bullet one\n- bullet two\n\n"
        "3. ordered three\n4. ordered four\n\n> quoted text\n\n---\n\n"
        "- [ ] open task\n- [x] done task\n");
    CHECK(!zip.empty());
    CHECK(Contains(zip, "word/document.xml"));
    const std::string document = ExtractZipEntry(zip, "word/document.xml");
    // XML 良构
    {
        tinyxml2::XMLDocument doc;
        CHECK_EQ(doc.Parse(document.data(), document.size()), tinyxml2::XML_SUCCESS);
    }
    CHECK(Contains(document, "<w:pStyle w:val=\"Heading1\"/>"));
    CHECK(Contains(document, "<w:b/>"));
    CHECK(Contains(document, "<w:i/>"));
    CHECK(Contains(document, "<w:strike/>"));
    CHECK(Contains(document, "w:fill="));           // 代码/高亮底纹
    CHECK(Contains(document, "<w:hyperlink r:id=\"rId"));
    CHECK(Contains(document, "w:numPr"));           // 列表
    CHECK(Contains(document, "w:pBdr"));            // 引用左线 / 水平线
    const std::string numbering = ExtractZipEntry(zip, "word/numbering.xml");
    CHECK(Contains(numbering, "<w:startOverride w:val=\"3\"/>"));
    const std::string styles = ExtractZipEntry(zip, "word/styles.xml");
    CHECK(Contains(styles, "w:styleId=\"Heading1\""));
    // XML 转义（<simple> 会被行内解析器识别为 HTML 标签，这里用裸字符验证）
    const std::string escaped = ExportDocxToString("Plain & simple < raw > text\n");
    CHECK(Contains(ExtractZipEntry(escaped, "word/document.xml"), "&amp;"));
    CHECK(Contains(ExtractZipEntry(escaped, "word/document.xml"), "&lt;"));
}

TEST("docx: tables produce grid columns and header shading") {
    const std::string zip = ExportDocxToString(
        "| name | value | note |\n| --- | :---: | ---: |\n| alpha | 1 | x |\n"
        "| beta | 22 | y |\n");
    const std::string document = ExtractZipEntry(zip, "word/document.xml");
    CHECK(Contains(document, "<w:tbl>"));
    CHECK(Contains(document, "<w:tblHeader/>"));
    CHECK(Contains(document, "w:jc w:val=\"right\""));
    CHECK(Contains(document, "w:jc w:val=\"center\""));
    tinyxml2::XMLDocument doc;
    CHECK_EQ(doc.Parse(document.data(), document.size()), tinyxml2::XML_SUCCESS);
}

TEST("docx: math converts to editable OMML") {
    const std::string zip = ExportDocxToString(
        "Inline $a^2 + b^2$ and block:\n\n$$\n\\frac{x}{y} + \\sqrt{z}\n$$\n");
    const std::string document = ExtractZipEntry(zip, "word/document.xml");
    CHECK(Contains(document, "<m:oMath>"));
    CHECK(Contains(document, "<m:oMathPara>")); // 块级公式
    CHECK(Contains(document, "<m:f><m:num>"));  // 分式
    CHECK(Contains(document, "<m:rad>"));       // 根式
    CHECK(Contains(document, "<m:sSup>"));      // 上标
    // LaTeX 未知命令降级为等宽文本，不产生残缺 XML
    const std::string bad = ExportDocxToString("$$\\nosuchcommand{x}$$\n");
    tinyxml2::XMLDocument doc;
    CHECK_EQ(doc.Parse(ExtractZipEntry(bad, "word/document.xml").data(),
                       ExtractZipEntry(bad, "word/document.xml").size()),
             tinyxml2::XML_SUCCESS);
}

TEST("docx: footnotes use native Word footnotes") {
    const std::string zip = ExportDocxToString(
        "Text has a note[^1] and another[^b].\n\n[^1]: first note\n\n"
        "[^b]: second note\n");
    const std::string document = ExtractZipEntry(zip, "word/document.xml");
    CHECK(Contains(document, "<w:footnoteReference w:id=\"1\"/>"));
    CHECK(Contains(document, "<w:footnoteReference w:id=\"2\"/>"));
    const std::string footnotes = ExtractZipEntry(zip, "word/footnotes.xml");
    CHECK(Contains(footnotes, "<w:footnote w:id=\"1\">"));
    CHECK(Contains(footnotes, "first note"));
    CHECK(Contains(footnotes, "second note"));
}

TEST("docx: mermaid exports as an SVG part wired through svgBlip") {
    const std::string zip = ExportDocxToString(
        "```mermaid\nflowchart LR\nA[Start] --> B{Choice}\nB -->|yes| C[End]\n```\n");
    const std::string document = ExtractZipEntry(zip, "word/document.xml");
    CHECK(Contains(document, "asvg:svgBlip"));
    CHECK(Contains(document, "<wp:extent"));
    const std::string svg = ExtractZipEntry(zip, "word/media/image1.svg");
    CHECK(Contains(svg, "<svg xmlns=\"http://www.w3.org/2000/svg\""));
    CHECK(Contains(svg, "<text")); // 节点文字在 SVG 里
    CHECK(Contains(svg, "Start"));
    // 占位 PNG 部件存在（OOXML 结构必需件，非视觉回退）
    const std::string png = ExtractZipEntry(zip, "word/media/image2.png");
    CHECK(png.size() > 8 && static_cast<unsigned char>(png[0]) == 0x89);
}

int main(int argc, char** argv) {
    InstallServices();
    return test::RunAll(argc > 1 ? argv[1] : nullptr);
}
