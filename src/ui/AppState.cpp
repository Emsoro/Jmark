// SPDX-License-Identifier: MIT
#include "AppState.h"

#include <algorithm>
#include <chrono>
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
    buffer.Assign(std::move(text));
    doc.Reset(buffer.LineCount());
    parser = std::make_unique<Parser>(buffer, doc);
    appliedBlocks_ = 0;
    parsedBlocks = 0;
    rows.Init(buffer.LineCount(), PreviewRowHeight());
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
    findTab = s.findTab;
    findMatches = s.findMatches;
    findMarks = s.findMarks;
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
    const size_t lineCount = buffer.LineCount();

    // The line -> block map has to follow the new line count. Without this the
    // lines an edit inserted stayed unmapped (-1) and the preview kept drawing
    // them as raw text until the whole document was reloaded.
    const size_t oldLineCount = doc.lineToBlock.size();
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
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto begin = std::chrono::steady_clock::now();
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

void AppState::ApplyBlockRowHeight(const Block& b) {
    if (b.kind == BlockKind::Footnote) {
        // Rendered in the collected list at the end; leave no gap here.
        rows.Update(b.lineBegin, 0.0f);
        return;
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
        // PaintBlock lays these out with a 22 DIP pitch and 6 DIP gap.
        // Guessing the same height keeps a newly typed paragraph from growing
        // its row (and shifting the rest of the document) on the first frame.
        first = PreviewRowHeight() + PreviewLinePitch() * static_cast<float>(lines - 1);
    } else {
        first = LineHeight() * static_cast<float>(lines);
        if (b.kind == BlockKind::Heading) first += Scale(6.0f) * b.level;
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

void AppState::MarkDirty() { dirty = true; }

} // namespace jrim
