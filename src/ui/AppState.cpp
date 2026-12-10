// SPDX-License-Identifier: MIT
#include "AppState.h"

#include <algorithm>
#include <chrono>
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
    rows.Init(buffer.LineCount(), kLineHeight);
    caret = 0;
    selAnchor = static_cast<size_t>(-1);
    caretColumn = 0;
    sourceScroll = 0.0f;
    previewScroll = 0.0f;
    findHit = 0;
    findPos = 0;
    dirty = false;
    if (resetUndo) { undo.clear(); redo.clear(); }
}

DocSnapshot AppState::Capture() const {
    DocSnapshot s;
    s.text = buffer.Slice(0, buffer.Size());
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
    s.undo = undo;
    s.redo = redo;
    return s;
}

void AppState::Restore(const DocSnapshot& s) {
    SetText(s.text, false);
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
    undo = s.undo;
    redo = s.redo;
    showWelcome = false;
}

void AppState::InvalidateFrom(size_t firstLine) {
    const Block* containing = doc.BlockForLine(firstLine);
    const size_t start = containing ? containing->lineBegin : firstLine;
    doc.revision++;
    doc.scanLine = std::min(doc.scanLine, start);
    for (size_t l = start; l < doc.lineToBlock.size(); ++l) doc.lineToBlock[l] = -1;
    while (!doc.blocks.empty() && doc.blocks.back().lineBegin >= start) {
        doc.blocks.pop_back();
    }
    if (parser) parser->ResetContinuation();
    appliedBlocks_ = 0;
    parsedBlocks = doc.blocks.size();
    rows.Init(buffer.LineCount(), kLineHeight);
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

    InvalidateFrom(firstLine);
    caret = offset + insert.size();
    caretColumn = 0;
    selAnchor = static_cast<size_t>(-1);
    dirty = true;
}

void AppState::Undo() {
    if (undo.empty()) return;
    const EditOp op = undo.back();
    undo.pop_back();
    const size_t firstLine = buffer.LineOf(op.offset);
    buffer.Edit(op.offset, op.inserted.size(), op.removed);
    redo.push_back(op);
    InvalidateFrom(firstLine);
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
    InvalidateFrom(firstLine);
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
    filePath = path;
    fileName = FileNameOf(path);
    openMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - begin).count();
    return true;
}

bool AppState::SaveFile(const std::wstring& path) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const std::string text = buffer.Slice(0, buffer.Size());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    filePath = path;
    fileName = FileNameOf(path);
    dirty = false;
    return true;
}

bool AppState::ParseBudget(size_t maxLines, double maxMs) {
    if (!parser || parser->Done()) return false;
    const auto begin = std::chrono::steady_clock::now();
    parser->ParseMore(maxLines, maxMs);
    bool changed = false;
    for (size_t i = appliedBlocks_; i < doc.blocks.size(); ++i) {
        const Block& b = doc.blocks[i];
        const size_t lines = std::max<size_t>(1, b.lineEnd - b.lineBegin);
        float first = kLineHeight * static_cast<float>(lines);
        if (b.kind == BlockKind::Heading) first += 6.0f * b.level;
        rows.Update(b.lineBegin, first);
        for (size_t l = b.lineBegin + 1; l < b.lineEnd && l < rows.Count(); ++l) {
            rows.Update(l, 0.0f);
        }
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
    if (findText.empty()) return;

    const std::string text = buffer.Slice(0, buffer.Size());
    if (findRegex) {
        try {
            std::regex re(wui::WideToUtf8(findText), std::regex::ECMAScript | std::regex::icase);
            for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it) {
                const auto m = *it;
                findMatches.emplace_back(static_cast<size_t>(m.position()),
                                         static_cast<size_t>(m.length()));
            }
        } catch (const std::regex_error&) {
            return;
        }
    } else {
        const std::string needle = wui::WideToUtf8(findText);
        size_t pos = 0;
        while ((pos = text.find(needle, pos)) != std::string::npos) {
            findMatches.emplace_back(pos, needle.size());
            pos += needle.empty() ? 1 : needle.size();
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
    sourceScroll = std::max(0.0f, static_cast<float>(line) * kLineHeight - kLineHeight * 2.0f);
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
    const size_t count = findMatches.size();
    size_t shift = 0;
    for (const auto& match : findMatches) {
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
