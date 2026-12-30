// SPDX-License-Identifier: MIT
#include "AppState.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>

#include "Core.h"

namespace jrim {
namespace {

void StripBom(std::string& s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
        s.erase(0, 3);
    }
}

void NormalizeEol(std::string& s) {
    if (s.empty() || std::memchr(s.data(), '\r', s.size()) == nullptr) return;
    size_t w = 0;
    for (size_t r = 0; r < s.size(); ++r) {
        char c = s[r];
        if (c == '\r') {
            if (r + 1 < s.size() && s[r + 1] == '\n') continue;
            c = '\n';
        }
        s[w++] = c;
    }
    s.resize(w);
}

std::wstring FileNameOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

} // namespace

void AppState::SetText(std::string text, bool resetUndo) {
    StripBom(text);
    NormalizeEol(text);
    ApplyText(text.data(), text.size(), resetUndo);
}

void AppState::SetTextRaw(const char* data, size_t len, bool resetUndo) {
    ApplyText(data, len, resetUndo);
}

void AppState::ApplyText(const char* data, size_t len, bool resetUndo) {
    buffer.AssignRange(data, len);
    doc.Reset(buffer.LineCount());
    parser = std::make_unique<Parser>(buffer, doc);
    appliedBlocks_ = 0;
    parsedBlocks = 0;
    rows.Init(buffer.LineCount(), PreviewRowHeight());
    RefreshBlankRows();
    caret = 0;
    selAnchor = static_cast<size_t>(-1);
    caretColumn = 0;
    sourceScroll = 0.0f;
    previewScroll = 0.0f;
    activeVerbatim = static_cast<size_t>(-1);
    tableSelActive = false;
    tableTextSel = false;
    tableSelBlock = 0;
    tableSelRow0 = tableSelCol0 = 0;
    tableSelRow1 = tableSelCol1 = 0;
    findHit = 0;
    findPos = 0;
    dirty = false;
    if (resetUndo) { undo.clear(); redo.clear(); }
}

void AppState::ResetBaseline() {
    baseline = buffer.Snapshot();
}

DocSnapshot AppState::Capture() const {
    DocSnapshot s;
    s.text = buffer.Snapshot();
    s.baseline = baseline;
    s.filePath = filePath;
    s.fileName = fileName;
    s.dirty = dirty;
    s.mode = mode;
    s.splitRatio = splitRatio;
    s.sourceScroll = sourceScroll;
    s.previewScroll = previewScroll;
    s.scrollSync = scrollSync;
    s.caret = caret;
    s.selAnchor = selAnchor;
    s.caretColumn = caretColumn;
    s.findOpen = findOpen;
    s.findText = findText;
    s.replaceText = replaceText;
    s.findRegex = findRegex;
    s.findTab = findTab;
    s.findHit = findHit;
    s.findPos = findPos;
    s.findMatchCount = findMatchCount;
    s.findMatches = findMatches;
    s.findMarks = findMarks;
    s.tableBlock = tableBlock;
    s.tableRow = tableRow;
    s.tableCol = tableCol;
    s.activeVerbatim = activeVerbatim;
    s.detailsState = doc.detailsState;
    s.undo = undo;
    s.redo = redo;
    return s;
}

void AppState::Restore(const DocSnapshot& s) {
    buffer.Restore(s.text);
    baseline = s.baseline;
    doc.Reset(buffer.LineCount());
    parser = std::make_unique<Parser>(buffer, doc);
    appliedBlocks_ = 0;
    parsedBlocks = 0;
    rows.Init(buffer.LineCount(), PreviewRowHeight());
    RefreshBlankRows();
    filePath = s.filePath;
    fileName = s.fileName;
    dirty = s.dirty;
    mode = s.mode;
    splitRatio = s.splitRatio;
    sourceScroll = s.sourceScroll;
    previewScroll = s.previewScroll;
    scrollSync = s.scrollSync;
    caret = std::min(s.caret, buffer.Size());
    selAnchor = s.selAnchor == static_cast<size_t>(-1)
        ? static_cast<size_t>(-1) : std::min(s.selAnchor, buffer.Size());
    caretColumn = s.caretColumn;
    findOpen = s.findOpen;
    findText = s.findText;
    replaceText = s.replaceText;
    findRegex = s.findRegex;
    // Legacy snapshots used findTab == 2 for the standalone mark page.
    findTab = s.findTab == 1 ? 1 : 0;
    findMatches = s.findMatches;
    // Mark buttons are temporarily removed from the find bar; do not restore
    // stale persisted marks that would stay highlighted with no UI to clear.
    findMarks.clear();
    RefreshFindMatches();
    findHit = s.findHit;
    findPos = s.findPos;
    findMatchCount = s.findMatchCount;
    tableBlock = s.tableBlock;
    tableRow = s.tableRow;
    tableCol = s.tableCol;
    tableSelActive = false;
    tableTextSel = false;
    tableSelBlock = 0;
    tableSelRow0 = tableSelCol0 = 0;
    tableSelRow1 = tableSelCol1 = 0;
    activeVerbatim = s.activeVerbatim;
    doc.detailsState = s.detailsState;
    undo = s.undo;
    redo = s.redo;
    showWelcome = false;
}

void AppState::InvalidateFrom(size_t firstLine) {
    const Block* containing = doc.BlockForLine(firstLine);
    size_t start = containing ? containing->lineBegin : firstLine;

    // A hand-typed table is built one character at a time. The line being typed
    // is not part of the table block yet (it is an empty paragraph or a lone
    // "|"), so rewinding only to that line makes the parser lose the open table
    // and each finished row becomes its own paragraph. Pull the previous block
    // back into the re-parse whenever it is a table ending exactly at this line,
    // or a single pipe-bearing line that can pair with this one into a table
    // header + delimiter. The edit stays O(one block), not O(document).
    if (start < buffer.LineCount()) {
        const auto next = std::lower_bound(doc.blocks.begin(), doc.blocks.end(), start,
            [](const Block& b, size_t line) { return b.lineBegin < line; });
        if (next != doc.blocks.begin()) {
            const Block& prev = *(next - 1);
            if (prev.lineEnd == start) {
                const bool prevTable = prev.kind == BlockKind::Table;
                const bool prevPipe = prev.lineBegin + 1 == prev.lineEnd &&
                    buffer.Line(prev.lineBegin).find('|') != std::string::npos;
                const bool herePipe = buffer.Line(start).find('|') != std::string::npos;
                if (prevTable || (prevPipe && herePipe)) start = prev.lineBegin;
            }
        }
    }
    // A <details> group is rebuilt as a unit: an edit on any line inside it
    // rewinds to the opening <details> line so the parser re-discovers the
    // summary and closing tag together with the blocks between them.
    for (const Doc::DetailsGroup& g : doc.details) {
        if (start >= g.startLine && start < g.endLine) {
            start = std::min(start, g.startLine);
            break;
        }
    }
    const size_t lineCount = buffer.LineCount();

    // The line -> block map has to follow the new line count. Without this the
    // lines an edit inserted stayed unmapped (-1) and the preview kept drawing
    // them as raw text until the whole document was reloaded.
    const size_t oldLineCount = doc.lineToBlock.size();
    if (!doc.detailsState.empty() && oldLineCount != lineCount) {
        // Keep toggled <details> state attached to its group when lines are
        // inserted or removed above it.
        const long long delta = static_cast<long long>(lineCount) -
                                static_cast<long long>(oldLineCount);
        std::unordered_map<size_t, bool> shifted;
        for (const auto& entry : doc.detailsState) {
            if (entry.first <= firstLine) {
                shifted[entry.first] = entry.second;
            } else {
                const long long moved = static_cast<long long>(entry.first) + delta;
                if (moved > static_cast<long long>(firstLine) &&
                    moved < static_cast<long long>(lineCount)) {
                    shifted[static_cast<size_t>(moved)] = entry.second;
                }
            }
        }
        doc.detailsState.swap(shifted);
    }
    if (oldLineCount != lineCount) {
        doc.lineToBlock.resize(lineCount, -1);
    }

    doc.revision++;
    doc.scanLine = std::min(doc.scanLine, start);

    // Drop the blocks that started at/after the edit in one shot instead of
    // walking the whole suffix. Their lineToBlock entries are left in place
    // (clearing them is O(document)); BlockForLine() ignores stale entries that
    // no longer span the line and the parser overwrites them as it re-parses.
    const auto first = std::lower_bound(doc.blocks.begin(), doc.blocks.end(), start,
        [](const Block& b, size_t line) { return b.lineBegin < line; });
    doc.blocks.resize(static_cast<size_t>(first - doc.blocks.begin()));
    // Same for <details> groups: everything from the rewound line on is
    // re-discovered by the parser, including groups after the edit.
    doc.details.erase(std::remove_if(doc.details.begin(), doc.details.end(),
        [start](const Doc::DetailsGroup& g) { return g.startLine >= start; }),
        doc.details.end());

    if (parser) parser->ResetContinuation();
    appliedBlocks_ = doc.blocks.size();
    parsedBlocks = doc.blocks.size();

    // Keep the existing heights: RowFenwick::Resize is O(changed rows × log n)
    // and the parser re-applies the real heights for the re-parsed spans on the
    // next frame. A full Init() here made every keystroke O(total lines).
    rows.Resize(lineCount, PreviewRowHeight());
    if (oldLineCount != lineCount) {
        // A newline shifted every later line, so the cached heights from here on
        // belong to the old lines. A blank line could inherit a tall table row
        // and the preview showed a huge gap above it. Drop the suffix to the
        // default and let ParseBudget re-measure the blocks that live there.
        rows.ResetFrom(start, PreviewRowHeight());
        // Blank lines in the reset suffix have no block to refresh them later;
        // give them the same height they will have once typed on.
        RefreshBlankRows(start);
    }
}

void AppState::AdjustFindAfterEdit(size_t offset, size_t removeLen, size_t insertLen) {
    if (findMatches.empty() && findMarks.empty()) return;
    const auto adjust = [&](std::vector<std::pair<size_t, size_t>>& list) {
        std::vector<std::pair<size_t, size_t>> next;
        next.reserve(list.size());
        for (const auto& match : list) {
            if (match.first + match.second <= offset) {
                next.push_back(match);                              // before the edit
            } else if (match.first >= offset + removeLen) {
                next.push_back({match.first + insertLen - removeLen, match.second});
            }
            // Anything overlapping the edit is dropped; RefreshFindMatches()
            // rebuilds the list from the new text when it is next needed.
        }
        list = std::move(next);
    };
    adjust(findMatches);
    adjust(findMarks);
    findMatchCount = findMatches.size();
    findHit = std::min(findHit, findMatchCount);
    findPos = findHit == 0 ? static_cast<size_t>(-1) : findMatches[findHit - 1].first;
}

void AppState::EditAt(size_t offset, size_t removeLen, const std::string& insert) {
    if (removeLen == 0 && insert.empty()) return;
    const size_t firstLine = buffer.LineOf(offset);
    std::string removed = buffer.Slice(offset, removeLen);
    buffer.Edit(offset, removeLen, insert);

    const auto now = std::chrono::steady_clock::now();
    EditOp op{offset, std::move(removed), insert, caret, offset + insert.size(), now};
    const bool merge = !undo.empty() && removeLen == 0 && insert.size() == 1 &&
        insert != "\n" && undo.back().removed.empty() &&
        undo.back().offset + undo.back().inserted.size() == offset &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - undo.back().time).count() <= 1000;
    if (merge) {
        undo.back().inserted += insert;
        undo.back().caretAfter = op.caretAfter;
        undo.back().time = now;
    } else {
        undo.push_back(std::move(op));
        if (undo.size() > 200) undo.erase(undo.begin());
    }
    redo.clear();

    AdjustFindAfterEdit(offset, removeLen, insert.size());
    InvalidateFrom(firstLine);
    // Re-parse the touched span now (bounded) instead of waiting for the next
    // timer frame. Until the parser runs the edited line has no Block, so the
    // preview painted it once as raw text and then reflowed it on the following
    // frame: typing `~~` or `==` made the formatted text flash between the raw
    // markers and the styled run even though the row height never changed.
    ParseBudget(2000, 4.0);
    caret = offset + insert.size();
    caretColumn = 0;
    selAnchor = static_cast<size_t>(-1);
    dirty = true;
}

bool AppState::SetCodeLanguage(size_t blockIndex, const std::string& language) {
    if (blockIndex >= doc.blocks.size()) return false;
    const Block block = doc.blocks[blockIndex];
    if (block.kind != BlockKind::Code) return false;
    if (block.lineBegin >= buffer.LineCount()) return false;
    const size_t lineStart = buffer.LineStart(block.lineBegin);
    const std::string oldLine = buffer.Line(block.lineBegin);
    // Keep the leading indentation and the run of fence characters; only the
    // info string after them is replaced.
    size_t i = 0;
    while (i < oldLine.size() && (oldLine[i] == ' ' || oldLine[i] == '\t')) ++i;
    if (i >= oldLine.size() || (oldLine[i] != '`' && oldLine[i] != '~')) return false;
    const char marker = oldLine[i];
    size_t j = i;
    while (j < oldLine.size() && oldLine[j] == marker) ++j;
    std::string lang = language;
    while (!lang.empty() && (lang.front() == ' ' || lang.front() == '\t')) lang.erase(lang.begin());
    while (!lang.empty() && (lang.back() == ' ' || lang.back() == '\t')) lang.pop_back();
    // A backtick fence's info string may not contain a backtick.
    if (marker == '`' && lang.find('`') != std::string::npos) return false;
    std::string newLine = oldLine.substr(0, j) + lang;
    if (newLine == oldLine) return false;
    const size_t prevCaret = caret;
    EditAt(lineStart, oldLine.size(), newLine);
    // EditAt parks the caret after the inserted text; keep it on the code body
    // (or wherever it was) instead of jumping up onto the fence line.
    const long long delta = static_cast<long long>(newLine.size()) -
                            static_cast<long long>(oldLine.size());
    long long moved = static_cast<long long>(prevCaret);
    if (prevCaret >= lineStart + oldLine.size()) {
        moved += delta;
    } else if (prevCaret > lineStart) {
        moved = static_cast<long long>(lineStart + newLine.size());
    }
    moved = std::max<long long>(0, std::min<long long>(moved,
        static_cast<long long>(buffer.Size())));
    caret = static_cast<size_t>(moved);
    selAnchor = static_cast<size_t>(-1);
    ParseBudget(2000, 4.0);
    return true;
}

bool AppState::ToggleTask(size_t blockIndex) {
    if (blockIndex >= doc.blocks.size()) return false;
    const Block block = doc.blocks[blockIndex];
    if (block.kind != BlockKind::Task || block.lineBegin >= buffer.LineCount()) return false;
    const size_t lineStart = buffer.LineStart(block.lineBegin);
    const std::string line = buffer.Line(block.lineBegin);
    // Locate `[ ]` / `[x]` / `[X]` after the list marker, matching the parser.
    size_t p = 0;
    while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
    if (p + 1 < line.size() && (line[p] == '-' || line[p] == '+' || line[p] == '*') &&
        (line[p + 1] == ' ' || line[p + 1] == '\t')) {
        p += 2;
    } else {
        size_t q = p;
        while (q < line.size() && std::isdigit(static_cast<unsigned char>(line[q]))) ++q;
        if (q < line.size() && (line[q] == '.' || line[q] == ')') &&
            q + 1 < line.size() && (line[q + 1] == ' ' || line[q + 1] == '\t')) {
            p = q + 2;
        } else {
            return false;
        }
    }
    if (p + 2 >= line.size() || line[p] != '[' || line[p + 2] != ']') return false;
    const char state = line[p + 1];
    if (state != ' ' && state != 'x' && state != 'X') return false;
    const size_t prevCaret = caret;
    const size_t prevAnchor = selAnchor;
    // EditAt parks the caret after the inserted byte; clicking a checkbox must
    // not move the caret or drop a selection in the document.
    EditAt(lineStart + p + 1, 1, std::string(1, state == ' ' ? 'x' : ' '));
    caret = prevCaret;
    selAnchor = prevAnchor;
    return true;
}

bool AppState::ToggleDetails(size_t startLine) {
    for (size_t i = 0; i < doc.details.size(); ++i) {
        if (doc.details[i].startLine != startLine) continue;
        Doc::DetailsGroup& group = doc.details[i];
        group.open = !group.open;
        doc.detailsState[startLine] = group.open;
        RefreshDetailsRows(group);
        return true;
    }
    return false;
}

void AppState::RefreshDetailsRows(const Doc::DetailsGroup& group) {
    const size_t lo = group.startLine;
    const size_t hi = std::min(group.endLine, rows.Count());
    for (size_t l = lo; l < hi; ++l) rows.Update(l, 0.0f);
    const auto first = std::lower_bound(doc.blocks.begin(), doc.blocks.end(), lo,
        [](const Block& b, size_t line) { return b.lineBegin < line; });
    for (auto it = first; it != doc.blocks.end() && it->lineBegin < hi; ++it) {
        if (it->details >= 0 && it->details < static_cast<int>(doc.details.size()) &&
            doc.details[static_cast<size_t>(it->details)].startLine == group.startLine) {
            ApplyBlockRowHeight(*it);
        }
    }
    if (group.open) {
        // Blank lines between the summary and the closing tag keep the same
        // spacing as blank lines outside the group.
        for (size_t l = lo; l < hi; ++l) {
            if (doc.BlockForLine(l) == nullptr) rows.Update(l, BlankLineHeight(l));
        }
    }
}

void AppState::Undo() {
    if (undo.empty()) return;
    const EditOp op = undo.back();
    undo.pop_back();
    const size_t firstLine = buffer.LineOf(op.offset);
    buffer.Edit(op.offset, op.inserted.size(), op.removed);
    redo.push_back(op);
    AdjustFindAfterEdit(op.offset, op.inserted.size(), op.removed.size());
    InvalidateFrom(firstLine);
    ParseBudget(2000, 4.0);
    caret = op.caretBefore;
    selAnchor = static_cast<size_t>(-1);
    dirty = true;
}

void AppState::Redo() {
    if (redo.empty()) return;
    const EditOp op = redo.back();
    redo.pop_back();
    buffer.Edit(op.offset, op.removed.size(), op.inserted);
    undo.push_back(op);
    const size_t firstLine = buffer.LineOf(op.offset);
    AdjustFindAfterEdit(op.offset, op.removed.size(), op.inserted.size());
    InvalidateFrom(firstLine);
    ParseBudget(2000, 4.0);
    caret = op.caretAfter;
    dirty = true;
}

bool AppState::OpenFile(const std::wstring& path) {
    const auto begin = std::chrono::steady_clock::now();
    bool loaded = false;
    // Large files are mapped and chunked straight from the view: no 100 MB
    // intermediate string, and no EOL rewrite when the file is already LF.
    // Files with a BOM or CR bytes fall back to the normalising stream path.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER fileSize{};
        if (GetFileSizeEx(file, &fileSize) && fileSize.QuadPart >= 0) {
            const size_t bytes = static_cast<size_t>(fileSize.QuadPart);
            if (bytes == 0) {
                SetTextRaw("", 0);
                loaded = true;
            } else {
                HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
                if (mapping) {
                    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
                    if (view) {
                        const char* data = static_cast<const char*>(view);
                        const bool hasBom = bytes >= 3 &&
                            static_cast<unsigned char>(data[0]) == 0xEF &&
                            static_cast<unsigned char>(data[1]) == 0xBB &&
                            static_cast<unsigned char>(data[2]) == 0xBF;
                        const bool hasCr = std::memchr(data, '\r', bytes) != nullptr;
                        if (!hasBom && !hasCr) {
                            SetTextRaw(data, bytes);
                            loaded = true;
                        }
                        UnmapViewOfFile(view);
                    }
                    CloseHandle(mapping);
                }
            }
        }
        CloseHandle(file);
    }
    if (!loaded) {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return false;
        const std::streamsize bytes = in.tellg();
        if (bytes < 0) return false;
        std::string text(static_cast<size_t>(bytes), '\0');
        in.seekg(0);
        if (bytes > 0) {
            in.read(text.data(), bytes);
            text.resize(static_cast<size_t>(in.gcount()));
        }
        in.close();
        SetText(std::move(text));
    }
    ResetBaseline();
    filePath = path;
    fileName = FileNameOf(path);
    openMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - begin).count();
    return true;
}

bool WriteTextAtomic(const std::wstring& path,
                     const std::shared_ptr<const BufferSnapshot>& snapshot) {
    if (path.empty() || !snapshot) return false;
    std::error_code ec;
    const std::wstring tmp = path + L".jmark-tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        if (!snapshot->WriteTo(out) || !out.flush()) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return false;
        }
        out.close();
        if (!out) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::filesystem::rename(tmp, std::filesystem::path(path), ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

bool AppState::SaveFile(const std::wstring& path) {
    if (!WriteTextAtomic(path, buffer.Snapshot())) return false;
    filePath = path;
    fileName = FileNameOf(path);
    dirty = false;
    // Only an explicit save moves the rollback point. Auto-save writes the
    // file directly and leaves this snapshot untouched.
    ResetBaseline();
    return true;
}

bool AppState::ParagraphContinues(size_t blockIndex) const {
    if (blockIndex >= doc.blocks.size()) return false;
    const Block& b = doc.blocks[blockIndex];
    if (b.kind != BlockKind::Paragraph) return false;
    const Block* next = blockIndex + 1 < doc.blocks.size()
                            ? &doc.blocks[blockIndex + 1] : nullptr;
    // Adjacent Paragraph blocks are CommonMark soft-break lines.
    if (next && next->kind == BlockKind::Paragraph &&
        next->lineBegin == b.lineEnd) {
        return true;
    }
    // The next source line is blank: it is about to become a paragraph
    // adjacent to this one (or is already a blank line the caret can sit on).
    // Omitting the trailing gap now keeps the caret and every row below still
    // when the first character is typed on that blank line.
    return b.lineEnd < buffer.LineCount() &&
           buffer.Line(b.lineEnd).find_first_not_of(" \t\r\n") == std::string::npos;
}

float AppState::BlankLineHeight(size_t line, const Block* following) const {
    // Match ParagraphContinues for the paragraph this blank line becomes when
    // the first character is typed: one line pitch if the next source line is
    // a paragraph or another blank line, otherwise pitch + row gap.
    if (!following && line + 1 < doc.lineToBlock.size()) {
        following = doc.BlockForLine(line + 1);
    }
    const bool nextParagraph = following &&
        following->kind == BlockKind::Paragraph && following->lineBegin == line + 1;
    const bool nextBlank = line + 1 < buffer.LineCount() &&
        buffer.Line(line + 1).find_first_not_of(" \t\r\n") == std::string::npos;
    return (nextParagraph || nextBlank) ? PreviewLinePitch()
                                        : PreviewRowHeight();
}

void AppState::RefreshBlankRows(size_t from) {
    for (size_t l = from; l < rows.Count(); ++l) {
        if (doc.BlockForLine(l) != nullptr) continue;
        if (buffer.Line(l).find_first_not_of(" \t\r\n") != std::string::npos) continue;
        rows.Update(l, BlankLineHeight(l));
    }
}

float AppState::ParagraphRowHeight(const Block& b) const {
    const size_t lines = std::max<size_t>(1, b.lineEnd - b.lineBegin);
    const size_t idx = static_cast<size_t>(&b - doc.blocks.data());
    return PreviewRowHeight() +
           PreviewLinePitch() * static_cast<float>(lines - 1) -
           (ParagraphContinues(idx) ? PreviewRowGap() : 0.0f);
}

void AppState::ApplyBlockRowHeight(const Block& b) {
    if (b.kind == BlockKind::Footnote) {
        // Rendered in the collected list at the end; leave no gap here.
        rows.Update(b.lineBegin, 0.0f);
        return;
    }
    if (b.kind == BlockKind::DetailsTag) {
        // <details> / </details> markup is structure only, never painted. A
        // closing tag also zeroes blank lines the parser skipped just above it
        // while the group sits collapsed.
        if (b.details >= 0 && static_cast<size_t>(b.details) < doc.details.size()) {
            const Doc::DetailsGroup& g = doc.details[static_cast<size_t>(b.details)];
            if (!g.open) {
                const size_t hi = std::min(g.endLine, rows.Count());
                for (size_t l = g.startLine; l < hi; ++l) {
                    if (l != g.summaryLine) rows.Update(l, 0.0f);
                }
                return;
            }
        }
        for (size_t l = b.lineBegin; l < b.lineEnd && l < rows.Count(); ++l) {
            rows.Update(l, 0.0f);
        }
        return;
    }
    if (b.kind == BlockKind::DetailsSummary) {
        // The summary header is always visible; a collapsed group hides every
        // line below it up to the closing tag, including unparsed blank lines.
        rows.Update(b.lineBegin, PreviewRowHeight());
        for (size_t l = b.lineBegin + 1; l < b.lineEnd && l < rows.Count(); ++l) {
            rows.Update(l, 0.0f);
        }
        if (b.details >= 0 && static_cast<size_t>(b.details) < doc.details.size()) {
            const Doc::DetailsGroup& g = doc.details[static_cast<size_t>(b.details)];
            if (!g.open) {
                const size_t hi = std::min(g.endLine, rows.Count());
                for (size_t l = g.startLine; l < hi; ++l) {
                    if (l != b.lineBegin) rows.Update(l, 0.0f);
                }
            }
        }
        return;
    }
    if (b.details >= 0 && static_cast<size_t>(b.details) < doc.details.size()) {
        const Doc::DetailsGroup& g = doc.details[static_cast<size_t>(b.details)];
        if (!g.open) {
            const size_t hi = std::min(g.endLine, rows.Count());
            for (size_t l = g.startLine; l < hi; ++l) {
                if (l != g.summaryLine) rows.Update(l, 0.0f);
            }
            return;
        }
    }
    // A paragraph's trailing gap depends on the line/block that follows it,
    // which may only be parsed later. Refresh the preceding paragraph (and the
    // blank line just above this one, which has no block of its own) now so
    // their heights are final before paint: otherwise the first keystroke on a
    // blank line shrinks the row above on the paint pass and moves the caret.
    if (b.kind == BlockKind::Paragraph && b.lineBegin > 0) {
        const size_t idx = static_cast<size_t>(&b - doc.blocks.data());
        const size_t blank = b.lineBegin - 1;
        if (blank < rows.Count() && doc.BlockForLine(blank) == nullptr &&
            buffer.Line(blank).find_first_not_of(" \t\r\n") == std::string::npos) {
            rows.Update(blank, BlankLineHeight(blank, &b));
        }
        if (idx > 0 && doc.blocks[idx - 1].kind == BlockKind::Paragraph &&
            doc.blocks[idx - 1].lineEnd >= blank) {
            rows.Update(doc.blocks[idx - 1].lineBegin,
                        ParagraphRowHeight(doc.blocks[idx - 1]));
        }
    }
    const size_t lines = std::max<size_t>(1, b.lineEnd - b.lineBegin);
    float first;
    if (b.kind == BlockKind::Quote) {
        // Quote lines draw a continuous 26 DIP accent bar with no gap between
        // adjacent lines, so start there (PaintBlock adds the trailing group gap
        // only after the last line of a quote).
        first = Scale(26.0f);
    } else if (b.kind == BlockKind::Paragraph || b.kind == BlockKind::Bullet ||
        b.kind == BlockKind::Ordered || b.kind == BlockKind::Task) {
        // Match PaintBlock's pitch and omitted trailing gap on pending soft
        // breaks, so a newly typed paragraph does not shift the rows below it.
        first = ParagraphRowHeight(b);
    } else {
        first = LineHeight() * static_cast<float>(lines);
        if (b.kind == BlockKind::Heading) first += Scale(6.0f) * b.level;
    }
    // Table, code and math blocks get their real height from PaintBlock (cell
    // wrapping, revealed raw markup, soft-wrapped code, expanded formula source),
    // which can be much taller than LineHeight()*lines. A keystroke inside such
    // a block runs InvalidateFrom -> ParseBudget -> ApplyBlockRowHeight; replacing
    // the measured height with this small estimate here and re-measuring on the
    // next paint made the whole document jump up and back on every character
    // (previewScroll is an absolute pixel offset). Keep the taller measured
    // height until the line count changes (InvalidateFrom resets the suffix then)
    // and PaintBlock re-measures it.
    if (b.kind == BlockKind::Table || b.kind == BlockKind::Code ||
        b.kind == BlockKind::Math) {
        if (b.lineBegin < rows.Count()) first = std::max(first, rows.Get(b.lineBegin));
    }
    rows.Update(b.lineBegin, first);
    for (size_t l = b.lineBegin + 1; l < b.lineEnd && l < rows.Count(); ++l) {
        rows.Update(l, 0.0f);
    }
}

bool AppState::SetFontScale(float scale) {
    const float next = std::clamp(scale, kMinFontScale, kMaxFontScale);
    if (std::fabs(next - fontScale) < 0.001f) return false;
    const float ratio = next / fontScale;
    fontScale = next;
    // Rebuild the row index at the new scale and re-apply every parsed block's
    // height; ParseBudget stops running once the parser is done.
    rows.Init(buffer.LineCount(), PreviewRowHeight());
    for (const Block& b : doc.blocks) ApplyBlockRowHeight(b);
    RefreshBlankRows();
    appliedBlocks_ = doc.blocks.size();
    sourceScroll = std::max(0.0f, sourceScroll * ratio);
    previewScroll = std::max(0.0f, previewScroll * ratio);
    return true;
}

bool AppState::ZoomFont(float steps) {
    return SetFontScale(fontScale + steps * kFontScaleStep);
}

bool AppState::ParseBudget(size_t maxLines, double maxMs) {
    if (!parser || parser->Done()) return false;
    const auto begin = std::chrono::steady_clock::now();
    parser->ParseMore(maxLines, maxMs);
    bool changed = false;
    for (size_t i = appliedBlocks_; i < doc.blocks.size(); ++i) {
        ApplyBlockRowHeight(doc.blocks[i]);
        changed = true;
    }
    appliedBlocks_ = doc.blocks.size();
    parsedBlocks = doc.blocks.size();
    parseMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - begin).count();
    return changed;
}

void AppState::RefreshFindMatches() {
    findMatches.clear();
    findMatchCount = 0;
    findHit = 0;
    findPos = static_cast<size_t>(-1);
    if (findText.empty() || buffer.Empty()) return;

    // Scan in windows and never materialise the whole document: a plain search
    // keeps `needle.size()` bytes of overlap so a match straddling a window
    // boundary is still found. Results are capped to bound memory.
    constexpr size_t kWindow = 64 * 1024;
    constexpr size_t kMaxMatches = 20000;
    size_t acceptedEnd = 0;

    if (findRegex) {
        constexpr size_t kOverlap = 8 * 1024;
        std::regex re;
        try {
            re = std::regex(wui::WideToUtf8(findText),
                            std::regex::ECMAScript | std::regex::icase);
        } catch (const std::regex_error&) {
            return;
        }
        for (size_t base = 0; base < buffer.Size() && findMatches.size() < kMaxMatches;
             base += kWindow) {
            const std::string hay = buffer.Slice(base, std::min(kWindow + kOverlap,
                                                               buffer.Size() - base));
            for (std::sregex_iterator it(hay.begin(), hay.end(), re), end; it != end; ++it) {
                const auto m = *it;
                const size_t start = base + static_cast<size_t>(m.position());
                const size_t length = static_cast<size_t>(m.length());
                if (start < acceptedEnd) continue;  // reported by the previous window
                findMatches.emplace_back(start, length);
                acceptedEnd = start + std::max<size_t>(length, 1);
                if (findMatches.size() >= kMaxMatches) break;
            }
        }
    } else {
        const std::string needle = wui::WideToUtf8(findText);
        if (needle.empty()) return;
        const size_t overlap = needle.size() > 1 ? needle.size() - 1 : 0;
        for (size_t base = 0; base < buffer.Size() && findMatches.size() < kMaxMatches;
             base += kWindow) {
            const std::string hay = buffer.Slice(base, std::min(kWindow + overlap,
                                                               buffer.Size() - base));
            for (size_t pos = hay.find(needle); pos != std::string::npos;) {
                const size_t start = base + pos;
                if (start >= base + kWindow) break;  // belongs to the next window
                if (start >= acceptedEnd) {
                    findMatches.emplace_back(start, needle.size());
                    acceptedEnd = start + needle.size();
                    if (findMatches.size() >= kMaxMatches) break;
                }
                pos = hay.find(needle, pos + 1);
            }
        }
    }
    findMatchCount = findMatches.size();
}

bool AppState::FindNext(bool forward) {
    if (findText.empty()) return false;
    if (findMatches.empty()) RefreshFindMatches();
    if (findMatches.empty()) return false;

    if (forward) {
        const size_t current = findHit == 0 ? static_cast<size_t>(-1) : findHit - 1;
        const size_t next = current == static_cast<size_t>(-1)
            ? 0 : (current + 1) % findMatches.size();
        findHit = next + 1;
    } else {
        const size_t current = findHit == 0 ? 0 : findHit - 1;
        const size_t prev = current == 0 ? findMatches.size() - 1 : current - 1;
        findHit = prev + 1;
    }
    const auto& match = findMatches[findHit - 1];
    findPos = match.first;
    caret = findPos;
    selAnchor = findPos + match.second;
    const size_t line = buffer.LineOf(findPos);
    sourceScroll = std::max(0.0f, static_cast<float>(line) * LineHeight() - LineHeight() * 2.0f);
    return true;
}

size_t AppState::ReplaceCurrent(const std::wstring& with) {
    if (findMatches.empty() || findHit == 0 || findHit > findMatches.size()) return 0;
    const auto match = findMatches[findHit - 1];
    EditAt(match.first, match.second, wui::WideToUtf8(with));
    RefreshFindMatches();
    if (!findMatches.empty()) {
        findHit = std::min(findHit, findMatches.size());
        findPos = findMatches[findHit - 1].first;
        caret = findPos;
        selAnchor = findPos + findMatches[findHit - 1].second;
    }
    return 1;
}

size_t AppState::ReplaceAll(const std::wstring& with) {
    if (findMatches.empty()) return 0;
    const std::string replacement = wui::WideToUtf8(with);
    // EditAt adjusts findMatches incrementally, so walk a copy of the offsets
    // captured before the first edit.
    const std::vector<std::pair<size_t, size_t>> matches = findMatches;
    const size_t count = matches.size();
    size_t shift = 0;
    for (const auto& match : matches) {
        EditAt(match.first + shift, match.second, replacement);
        shift += replacement.size() - match.second;
    }
    RefreshFindMatches();
    return count;
}

void AppState::ToggleMark() {
    if (findHit == 0 || findHit > findMatches.size()) return;
    const auto match = findMatches[findHit - 1];
    auto it = std::find_if(findMarks.begin(), findMarks.end(),
        [&](const auto& m) { return m.first == match.first; });
    if (it != findMarks.end()) findMarks.erase(it);
    else findMarks.push_back(match);
}

namespace {

// Leading indentation plus a Markdown list marker, mirroring Parser.cpp's
// list recogniser (2 visual columns per nesting level).
struct ListPrefix {
    bool list = false;
    bool ordered = false;
    bool task = false;
    char bullet = '-';
    char orderedDelim = '.';
    int ordinal = 1;
    size_t indentBytes = 0;
    size_t indentCols = 0;
    size_t prefixBytes = 0;  // indent + marker, in bytes
    size_t contentCols = 0;  // visual column where the item's text starts
    std::string indentText;
};

ListPrefix ParseListPrefix(std::string_view line) {
    ListPrefix out;
    size_t i = 0;
    size_t cols = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        if (line[i] == '\t') cols = (cols / 4 + 1) * 4;
        else ++cols;
        ++i;
    }
    out.indentBytes = i;
    out.indentCols = cols;
    out.indentText = std::string(line.substr(0, i));
    if (i >= line.size()) return out;

    size_t p = i;
    const char c = line[p];
    if (c == '-' || c == '*' || c == '+') {
        if (p + 1 >= line.size() || (line[p + 1] != ' ' && line[p + 1] != '\t')) return out;
        out.bullet = c;
        p += 2;
        if (p + 3 < line.size() && line[p] == '[' &&
            (line[p + 1] == ' ' || line[p + 1] == 'x' || line[p + 1] == 'X') &&
            line[p + 2] == ']' && (line[p + 3] == ' ' || line[p + 3] == '\t')) {
            out.task = true;
            p += 4;
        }
    } else if (c >= '0' && c <= '9') {
        size_t q = p;
        unsigned long ordinal = 0;
        while (q < line.size() && line[q] >= '0' && line[q] <= '9') {
            ordinal = std::min<unsigned long>(
                100000, ordinal * 10 + static_cast<unsigned long>(line[q] - '0'));
            ++q;
        }
        if (q >= line.size() || (line[q] != '.' && line[q] != ')') ||
            q + 1 >= line.size() || (line[q + 1] != ' ' && line[q + 1] != '\t')) {
            return out;
        }
        out.ordered = true;
        out.ordinal = static_cast<int>(ordinal);
        out.orderedDelim = line[q];
        p = q + 2;
    } else {
        return out;
    }
    out.list = true;
    out.prefixBytes = p;
    out.contentCols = cols + (p - i);
    return out;
}

bool IsVerbatimOrTableLine(const Doc& doc, size_t line) {
    const Block* b = doc.BlockForLine(line);
    return b && (b->kind == BlockKind::Code || b->kind == BlockKind::Math ||
                 b->kind == BlockKind::Table);
}

bool IsListContextLine(const Doc& doc, const TextBuffer& buffer, size_t line) {
    const Block* b = doc.BlockForLine(line);
    if (b && b->listCol > 0) return true;
    return line > 0 && ParseListPrefix(buffer.Line(line - 1)).list;
}

} // namespace

bool AppState::HandleListEnter() {
    if (selAnchor != static_cast<size_t>(-1)) {
        const size_t a = std::min(caret, selAnchor);
        const size_t b = std::max(caret, selAnchor);
        if (b > a) EditAt(a, b - a, "");
    }
    const size_t at = std::min(caret, buffer.Size());
    const size_t line = buffer.LineOf(at);
    const size_t ls = buffer.LineStart(line);
    const size_t le = buffer.LineEnd(line);
    if (IsVerbatimOrTableLine(doc, line)) return false;

    const std::string text = buffer.Line(line);
    const size_t rel = at - ls;
    const ListPrefix info = ParseListPrefix(text);
    if (!info.list || rel < info.prefixBytes) return false;

    if (text.find_first_not_of(" \t\r\n", info.prefixBytes) == std::string::npos) {
        // Typora: Enter on an empty item cancels the marker and leaves an
        // empty paragraph, so a second Enter ends the list.
        EditAt(ls, le - ls, "");
        return true;
    }

    std::string prefix = info.indentText;
    if (info.ordered) {
        prefix += std::to_string(std::min(info.ordinal + 1, 100000));
        prefix += info.orderedDelim;
        prefix += ' ';
    } else if (info.task) {
        prefix += info.bullet;
        prefix += " [ ] ";
    } else {
        prefix += info.bullet;
        prefix += ' ';
    }
    const std::string tail = text.substr(rel);
    EditAt(at, le - at, "\n" + prefix + tail);
    caret = at + 1 + prefix.size();
    return true;
}

bool AppState::HandleListBackspace() {
    const size_t at = std::min(caret, buffer.Size());
    const size_t line = buffer.LineOf(at);
    const size_t ls = buffer.LineStart(line);
    const size_t le = buffer.LineEnd(line);
    if (IsVerbatimOrTableLine(doc, line)) return false;

    const std::string text = buffer.Line(line);
    const ListPrefix info = ParseListPrefix(text);
    if (info.list && at == ls + info.prefixBytes) {
        const bool emptyItem =
            text.find_first_not_of(" \t\r\n", info.prefixBytes) == std::string::npos;
        std::string indent;
        if (emptyItem) {
            // Stay one level below the preceding item (its content column), so
            // typing a bullet next creates a nested item with the next symbol.
            if (line > 0) {
                const ListPrefix prev = ParseListPrefix(buffer.Line(line - 1));
                if (prev.list && prev.indentCols <= info.indentCols) {
                    indent.assign(std::min<size_t>(64, prev.contentCols), ' ');
                }
            }
        } else {
            indent = info.indentText;
        }
        EditAt(ls, info.prefixBytes, indent);
        return true;
    }

    // Typora deletes an empty indentation-only paragraph inside a list in one
    // step: remove the line and put the caret back at the previous line's end,
    // instead of eating its spaces one by one. Applies from anywhere on that
    // line, including after a previous Backspace already removed one space.
    if (line > 0 && !text.empty() &&
        text.find_first_not_of(" \t\r\n") == std::string::npos &&
        IsListContextLine(doc, buffer, line)) {
        EditAt(ls - 1, (le - ls) + 1, "");
        return true;
    }
    return false;
}

bool AppState::HandleListIndent(bool outdent, bool topLevelOnly) {
    const size_t at = std::min(caret, buffer.Size());
    const size_t line = buffer.LineOf(at);
    const size_t ls = buffer.LineStart(line);
    if (IsVerbatimOrTableLine(doc, line)) return false;

    const std::string text = buffer.Line(line);
    const ListPrefix info = ParseListPrefix(text);
    if (!info.list && !IsListContextLine(doc, buffer, line)) return false;
    const size_t rel = at - ls;

    if (outdent) {
        if (info.list && info.indentCols < 2) {
            EditAt(ls, info.prefixBytes, "");
            caret = ls + (rel >= info.prefixBytes ? rel - info.prefixBytes : 0);
            return true;
        }
        if (topLevelOnly) return false;
        size_t remove = 0;
        size_t cols = 0;
        while (remove < text.size() && cols < 2 &&
               (text[remove] == ' ' || text[remove] == '\t')) {
            if (text[remove] == '\t') cols = (cols / 4 + 1) * 4;
            else ++cols;
            ++remove;
        }
        if (remove == 0) return false;
        EditAt(ls, remove, "");
        caret = ls + (rel >= remove ? rel - remove : 0);
        return true;
    }
    if (topLevelOnly) return false;
    EditAt(ls, 0, "  ");
    caret = ls + 2 + rel;
    return true;
}

void AppState::ApplyFormat(FormatCommand cmd) {
    const size_t a = selAnchor == static_cast<size_t>(-1)
        ? caret : std::min(caret, selAnchor);
    const size_t b = selAnchor == static_cast<size_t>(-1)
        ? caret : std::max(caret, selAnchor);
    const bool hasSel = b > a;

    const auto setSelection = [&](size_t c, size_t anchor) {
        caret = std::min(c, buffer.Size());
        selAnchor = anchor == static_cast<size_t>(-1)
            ? static_cast<size_t>(-1) : std::min(anchor, buffer.Size());
        caretColumn = 0;
    };

    const auto toggleInline = [&](const std::string& mark) {
        const size_t n = mark.size();
        if (hasSel) {
            const std::string before = a >= n ? buffer.Slice(a - n, n) : std::string();
            const std::string after = b + n <= buffer.Size() ? buffer.Slice(b, n) : std::string();
            if (before == mark && after == mark) {
                const std::string inner = buffer.Slice(a, b - a);
                EditAt(a - n, (b - a) + 2 * n, inner);
                setSelection(a - n, b - n);
                return;
            }
            std::string inner = buffer.Slice(a, b - a);
            if (inner.size() >= 2 * n && inner.compare(0, n, mark) == 0 &&
                inner.compare(inner.size() - n, n, mark) == 0) {
                inner = inner.substr(n, inner.size() - 2 * n);
                EditAt(a, b - a, inner);
                setSelection(a, a + inner.size());
                return;
            }
            EditAt(a, b - a, mark + inner + mark);
            setSelection(a + n, b + n);
        } else {
            EditAt(a, 0, mark + mark);
            setSelection(a + n, static_cast<size_t>(-1));
        }
    };

    const auto toggleLinePrefix = [&](const std::string& prefix) {
        const size_t line = buffer.LineOf(std::min(caret, buffer.Size()));
        const size_t ls = buffer.LineStart(line);
        const std::string text = buffer.Line(line);
        const size_t rel = caret > ls ? std::min(caret - ls, text.size()) : 0;
        if (text.compare(0, prefix.size(), prefix) == 0) {
            EditAt(ls, prefix.size(), "");
            setSelection(ls + (rel >= prefix.size() ? rel - prefix.size() : 0),
                         static_cast<size_t>(-1));
        } else {
            EditAt(ls, 0, prefix);
            setSelection(ls + prefix.size() + rel, static_cast<size_t>(-1));
        }
    };

    const auto setHeadingLevel = [&](int level, size_t caretLine) {
        const size_t ls = buffer.LineStart(caretLine);
        const size_t le = buffer.LineEnd(caretLine);
        std::string text = buffer.Line(caretLine);
        const size_t rel = caret > ls ? std::min(caret - ls, text.size()) : 0;
        size_t i = 0;
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
        size_t hashes = 0;
        size_t j = i;
        while (j < text.size() && text[j] == '#') { ++hashes; ++j; }
        size_t strip = 0;
        if (hashes >= 1 && hashes <= 6 &&
            (j == text.size() || text[j] == ' ' || text[j] == '\t')) {
            strip = j;
            if (strip < text.size() && (text[strip] == ' ' || text[strip] == '\t')) ++strip;
            text.erase(0, strip);
        }
        std::string prefix;
        if (level > 0) prefix = std::string(static_cast<size_t>(level), '#') + " ";
        EditAt(ls, le - ls, prefix + text);
        const size_t nextRel = rel >= strip ? rel - strip + prefix.size() : prefix.size();
        setSelection(ls + std::min(nextRel, prefix.size() + text.size()),
                     static_cast<size_t>(-1));
    };

    const auto currentHeadingLevel = [&](size_t caretLine) -> int {
        const std::string text = buffer.Line(caretLine);
        size_t i = 0;
        while (i < text.size() && i < 3 && text[i] == ' ') ++i;
        size_t j = i;
        while (j < text.size() && text[j] == '#') ++j;
        const size_t hashes = j - i;
        if (hashes >= 1 && hashes <= 6 &&
            (j == text.size() || text[j] == ' ' || text[j] == '\t')) {
            return static_cast<int>(hashes);
        }
        return 0;
    };

    const auto insertSkeleton = [&](const std::string& skeleton, size_t caretInBlock) {
        const size_t line = buffer.LineOf(std::min(caret, buffer.Size()));
        const size_t ls = buffer.LineStart(line);
        EditAt(ls, 0, skeleton);
        setSelection(ls + caretInBlock, static_cast<size_t>(-1));
    };

    const auto insertLinkOrImage = [&](bool image) {
        const std::string label = hasSel ? buffer.Slice(a, b - a)
                                         : (image ? "图片" : "文字");
        const std::string prefix = image ? "![" : "[";
        const std::string body = prefix + label + "](url)";
        EditAt(a, hasSel ? b - a : 0, body);
        const size_t urlAt = a + prefix.size() + label.size() + 2; // after "]("
        setSelection(urlAt, urlAt + 3);
    };

    const auto changeIndent = [&](bool outdent) {
        const size_t firstLine = buffer.LineOf(a);
        const size_t lastLine = buffer.LineOf(b > a ? b - 1 : a);
        const size_t from = buffer.LineStart(firstLine);
        std::vector<std::pair<size_t, long long>> edits;
        for (size_t l = lastLine + 1; l-- > firstLine;) {
            const size_t ls = buffer.LineStart(l);
            const std::string text = buffer.Line(l);
            if (!outdent) {
                EditAt(ls, 0, "    ");
                edits.push_back({ls, 4});
            } else {
                size_t n = 0;
                while (n < text.size() && n < 4 && text[n] == ' ') ++n;
                if (n) {
                    EditAt(ls, n, "");
                    edits.push_back({ls, -static_cast<long long>(n)});
                }
            }
        }
        const auto shifted = [&](size_t off) {
            long long delta = 0;
            for (const auto& e : edits) {
                if (e.first <= off) delta += e.second;
            }
            return static_cast<size_t>(std::max<long long>(0, static_cast<long long>(off) + delta));
        };
        setSelection(shifted(a), shifted(b));
        (void)from;
    };

    switch (cmd) {
        case FormatCommand::Bold:        toggleInline("**"); break;
        case FormatCommand::Italic:      toggleInline("*"); break;
        case FormatCommand::InlineCode:  toggleInline("`"); break;
        case FormatCommand::Strike:      toggleInline("~~"); break;
        case FormatCommand::Highlight:   toggleInline("=="); break;
        case FormatCommand::InlineMath:  toggleInline("$"); break;
        case FormatCommand::Link:        insertLinkOrImage(false); break;
        case FormatCommand::Image:       insertLinkOrImage(true); break;
        case FormatCommand::ClearFormat: {
            // Unwrap one layer of inline markup around the selection, or strip
            // the block marker from the caret's line.
            static const char* kMarks[] = {"**", "~~", "==", "*", "`", "$"};
            bool unwrapped = false;
            if (hasSel) {
                for (const char* m : kMarks) {
                    const std::string mark(m);
                    const size_t n = mark.size();
                    const std::string before = a >= n ? buffer.Slice(a - n, n) : std::string();
                    const std::string after = b + n <= buffer.Size() ? buffer.Slice(b, n) : std::string();
                    if (before == mark && after == mark) {
                        const std::string inner = buffer.Slice(a, b - a);
                        EditAt(a - n, (b - a) + 2 * n, inner);
                        setSelection(a - n, b - n);
                        unwrapped = true;
                        break;
                    }
                }
            }
            if (!unwrapped) setHeadingLevel(0, buffer.LineOf(std::min(caret, buffer.Size())));
            break;
        }
        case FormatCommand::Heading1: case FormatCommand::Heading2:
        case FormatCommand::Heading3: case FormatCommand::Heading4:
        case FormatCommand::Heading5: case FormatCommand::Heading6:
            setHeadingLevel(1 + static_cast<int>(cmd) - static_cast<int>(FormatCommand::Heading1),
                            buffer.LineOf(std::min(caret, buffer.Size())));
            break;
        case FormatCommand::Paragraph:
            setHeadingLevel(0, buffer.LineOf(std::min(caret, buffer.Size())));
            break;
        case FormatCommand::HeadingUp:
        case FormatCommand::HeadingDown: {
            const size_t line = buffer.LineOf(std::min(caret, buffer.Size()));
            const int level = currentHeadingLevel(line);
            const int next = std::clamp(
                level + (cmd == FormatCommand::HeadingUp ? -1 : 1), 0, 6);
            setHeadingLevel(next, line);
            break;
        }
        case FormatCommand::InsertTable:
            insertSkeleton("| 列 1 | 列 2 |\n| --- | --- |\n|  |  |\n", 2);
            break;
        case FormatCommand::InsertCode:
            insertSkeleton("```\n\n```\n", 4);
            break;
        case FormatCommand::InsertMath:
            insertSkeleton("$$\n\n$$\n", 3);
            break;
        case FormatCommand::InsertQuote:        toggleLinePrefix("> "); break;
        case FormatCommand::InsertOrderedList:  toggleLinePrefix("1. "); break;
        case FormatCommand::InsertBulletList:   toggleLinePrefix("- "); break;
        case FormatCommand::InsertTaskList:     toggleLinePrefix("- [ ] "); break;
        case FormatCommand::Indent:   changeIndent(false); break;
        case FormatCommand::Outdent:
            // Ctrl+[ on a top-level list item exits the list; indented lines
            // keep the existing four-space outdent.
            if (hasSel || !HandleListIndent(true, true)) changeIndent(true);
            break;
    }
}

void AppState::MarkDirty() { dirty = true; }

} // namespace jrim
