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
#include <string>
#include <vector>

#include "AppState.h"
#include "Buffer.h"
#include "Highlight.h"
#include "Layout.h"
#include "MathRender.h"
#include "Model.h"
#include "Parser.h"
#include "SoftwareRender.h"
#include "Table.h"
#include "TextInput.h"
#include "Theme.h"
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
    CHECK(LangFromString("unknown-lang") == Lang::None);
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

TEST("root layout: find strip and view modes move the content") {
    RootFixture ui(kSampleDoc);
    ui.state->sidebarOpen = false;
    ui.state->mode = Mode::Source;
    ui.state->findOpen = false;
    ui.Layout(1200.0f, 800.0f);
    CHECK_EQ(ui.find->Bounds().h, 0.0f);
    CHECK_EQ(ui.preview->Bounds().w, 0.0f);      // source-only: preview retired
    CHECK_EQ(ui.source->Bounds().w, 1200.0f);
    CHECK_EQ(ui.status->Bounds().h, 42.0f);

    ui.state->mode = Mode::Split;
    ui.state->findOpen = true;
    ui.Layout(1200.0f, 800.0f);
    CHECK_EQ(ui.find->Bounds().h, 148.0f);
    CHECK(ui.source->Bounds().w > 0.0f);
    CHECK(ui.preview->Bounds().w > 0.0f);
    CHECK_NEAR(ui.source->Bounds().w + ui.preview->Bounds().w + 8.0f, 1200.0f, 1.0f);
    // The find strip sits above the status bar and shrinks the work area.
    CHECK_NEAR(ui.find->Bounds().y, 800.0f - 42.0f - 148.0f, 0.5f);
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

TEST("about card: logo header, version line and a single close button") {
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
    // The description is part of the card, not a separate dialog.
    CHECK(Contains(ops, "Markdown"));

    // Escape and Enter both close it; every other key is swallowed while it is up.
    CHECK(about.OnKeyDown(VK_ESCAPE, 0));
    CHECK(!about.Active());

    AboutLayer second(L"2.2.0");
    second.SetBounds(wui::Rect{0.0f, 0.0f, 1000.0f, 700.0f});
    CHECK(second.OnKeyDown(VK_RETURN, 0));
    CHECK(!second.Active());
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

int main(int argc, char** argv) {
    InstallServices();
    return test::RunAll(argc > 1 ? argv[1] : nullptr);
}
