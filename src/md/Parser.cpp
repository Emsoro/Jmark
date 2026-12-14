// SPDX-License-Identifier: MIT
#include "Parser.h"

#include <algorithm>
#include <chrono>
#include <cctype>

namespace jrim {
namespace {

std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

size_t LeadingSpaces(const std::string& s) {
    size_t n = 0;
    while (n < s.size() && s[n] == ' ') ++n;
    return n;
}

bool IsHr(const std::string& s) {
    const std::string t = Trim(s);
    if (t.size() < 3) return false;
    const char c = t[0];
    if (c != '-' && c != '*' && c != '_') return false;
    for (char ch : t) {
        if (ch != c && ch != ' ' && ch != '\t') return false;
    }
    return t.find_first_not_of(" \t") != std::string::npos;
}

bool IsSetext(const std::string& s, int& level) {
    const std::string t = Trim(s);
    if (t.empty()) return false;
    const char c = t[0];
    if ((c != '=' && c != '-') || t.size() < 1) return false;
    for (char ch : t) if (ch != c) return false;
    level = c == '=' ? 1 : 2;
    return true;
}

bool IsTableDelimiter(const std::string& s) {
    const std::string t = Trim(s);
    if (t.find('|') == std::string::npos) return false;
    bool seenDash = false;
    for (char ch : t) {
        if (ch == '-') seenDash = true;
        else if (ch != '|' && ch != ':' && ch != ' ' && ch != '\t') return false;
    }
    return seenDash;
}

bool StartsWithFence(const std::string& s, char& ch, int& len) {
    const size_t indent = LeadingSpaces(s);
    if (indent > 3 || indent >= s.size()) return false;
    ch = s[indent];
    if (ch != '`' && ch != '~') return false;
    size_t i = indent;
    while (i < s.size() && s[i] == ch) ++i;
    if (i - indent < 3) return false;
    len = static_cast<int>(i - indent);
    return true;
}

} // namespace

void Parser::Mark(const Block& b) {
    const int index = static_cast<int>(doc_.blocks.size());
    doc_.blocks.push_back(b);
    for (size_t l = b.lineBegin; l < b.lineEnd && l < doc_.lineToBlock.size(); ++l) {
        doc_.lineToBlock[l] = index;
    }
}

size_t Parser::ParseMore(size_t maxLines, double maxMs) {
    const auto begin = std::chrono::steady_clock::now();
    size_t consumed = 0;
    while (consumed < maxLines && !Done()) {
        ParseOne();
        ++consumed;
        if (maxMs > 0 && (consumed & 31) == 0) {
            const double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - begin).count();
            if (ms >= maxMs) break;
        }
    }
    return consumed;
}

bool Parser::ParseOne() {
    const size_t line = doc_.scanLine;
    const std::string raw = buffer_.Line(line);
    const size_t lineStart = buffer_.LineStart(line);
    const size_t after = buffer_.LineStart(line + 1);
    const std::string trimmed = Trim(raw);

    // --- fenced code continuation -------------------------------------------
    if (activeCode_ >= 0) {
        Block& b = doc_.blocks[static_cast<size_t>(activeCode_)];
        bool closes = false;
        char c = 0; int n = 0;
        if (StartsWithFence(raw, c, n) && c == fenceChar_ && n >= fenceLen_ &&
            Trim(raw.substr(LeadingSpaces(raw) + n)).empty()) closes = true;
        if (closes || line + 1 >= buffer_.LineCount()) {
            b.lineEnd = line + 1;
            b.end = after;
            for (size_t l = b.lineBegin; l < b.lineEnd && l < doc_.lineToBlock.size(); ++l) {
                doc_.lineToBlock[l] = activeCode_;
            }
            activeCode_ = -1;
        } else {
            b.lineEnd = line + 1;
            b.end = after;
            if (line < doc_.lineToBlock.size()) doc_.lineToBlock[line] = activeCode_;
        }
        ++doc_.scanLine;
        return true;
    }

    // --- math block continuation ---------------------------------------------
    if (activeMath_ >= 0) {
        Block& b = doc_.blocks[static_cast<size_t>(activeMath_)];
        b.lineEnd = line + 1;
        b.end = after;
        if (line < doc_.lineToBlock.size()) doc_.lineToBlock[line] = activeMath_;
        if (trimmed.rfind("$$", 0) == 0) activeMath_ = -1;
        ++doc_.scanLine;
        return true;
    }

    if (trimmed.empty()) { ++doc_.scanLine; return true; }

    // --- table continuation --------------------------------------------------
    if (activeTable_ >= 0) {
        if (!trimmed.empty() && trimmed.find('|') != std::string::npos) {
            Block& b = doc_.blocks[static_cast<size_t>(activeTable_)];
            b.lineEnd = line + 1;
            b.end = after;
            if (line < doc_.lineToBlock.size()) doc_.lineToBlock[line] = activeTable_;
            if (b.lineEnd - b.lineBegin >= 512) activeTable_ = -1;
            ++doc_.scanLine;
            return true;
        }
        activeTable_ = -1;
    }

    // --- setext heading turns a preceding paragraph into a heading ----------
    int setext = 0;
    if (IsSetext(trimmed, setext) && !doc_.blocks.empty()) {
        Block& prev = doc_.blocks.back();
        if (prev.kind == BlockKind::Paragraph && prev.lineBegin + 1 == line) {
            prev.kind = BlockKind::Heading;
            prev.level = setext;
            prev.lineEnd = line + 1;
            prev.end = after;
            if (line < doc_.lineToBlock.size()) {
                doc_.lineToBlock[line] = static_cast<int>(doc_.blocks.size() - 1);
            }
            ++doc_.scanLine;
            return true;
        }
    }

    // --- ATX heading ---------------------------------------------------------
    {
        size_t i = 0;
        while (i < raw.size() && raw[i] == '#') ++i;
        if (i >= 1 && i <= 6 && i < raw.size() && raw[i] == ' ') {
            Block b;
            b.kind = BlockKind::Heading;
            b.level = static_cast<int>(i);
            b.lineBegin = line; b.lineEnd = line + 1;
            b.start = lineStart; b.end = after;
            b.contentStart = lineStart + i + 1;
            Mark(b);
            ++doc_.scanLine;
            return true;
        }
    }

    // --- horizontal rule ----------------------------------------------------
    if (IsHr(raw)) {
        Block b;
        b.kind = BlockKind::HorizontalRule;
        b.lineBegin = line; b.lineEnd = line + 1;
        b.start = lineStart; b.end = after;
        b.contentStart = lineStart + LeadingSpaces(raw);
        Mark(b);
        ++doc_.scanLine;
        return true;
    }

    // --- fenced code ---------------------------------------------------------
    {
        char c = 0; int n = 0;
        if (StartsWithFence(raw, c, n)) {
            Block b;
            b.kind = BlockKind::Code;
            b.lineBegin = line; b.lineEnd = line + 1;
            b.start = lineStart; b.end = after;
            const size_t infoStart = LeadingSpaces(raw) + n;
            b.contentStart = buffer_.LineStart(line + 1);
            b.language = Trim(raw.substr(infoStart));
            Mark(b);
            activeCode_ = static_cast<int>(doc_.blocks.size() - 1);
            fenceChar_ = c; fenceLen_ = n;
            ++doc_.scanLine;
            return true;
        }
    }

    // --- math block ----------------------------------------------------------
    if (trimmed.rfind("$$", 0) == 0) {
        Block b;
        b.kind = BlockKind::Math;
        b.lineBegin = line; b.lineEnd = line + 1;
        b.start = lineStart; b.end = after;
        b.contentStart = lineStart + LeadingSpaces(raw) + 2;
        Mark(b);
        if (trimmed.size() <= 2 || trimmed.find("$$", 2) == std::string::npos) {
            activeMath_ = static_cast<int>(doc_.blocks.size() - 1);
        }
        ++doc_.scanLine;
        return true;
    }

    // --- table start ---------------------------------------------------------
    if (trimmed.find('|') != std::string::npos && line + 1 < buffer_.LineCount() &&
        IsTableDelimiter(buffer_.Line(line + 1))) {
        Block b;
        b.kind = BlockKind::Table;
        b.lineBegin = line; b.lineEnd = line + 2;
        b.start = lineStart; b.end = buffer_.LineStart(line + 2);
        b.contentStart = lineStart + LeadingSpaces(raw);
        Mark(b);
        activeTable_ = static_cast<int>(doc_.blocks.size() - 1);
        doc_.scanLine += 2;
        return true;
    }

    // --- quote ---------------------------------------------------------------
    {
        size_t indent = LeadingSpaces(raw);
        if (indent < raw.size() && raw[indent] == '>') {
            int depth = 0;
            size_t p = indent;
            while (p < raw.size() && raw[p] == '>') {
                ++depth;
                ++p;
                if (p < raw.size() && raw[p] == ' ') ++p;
            }
            Block b;
            b.kind = BlockKind::Quote;
            b.level = depth;
            b.lineBegin = line; b.lineEnd = line + 1;
            b.start = lineStart; b.end = after;
            b.contentStart = lineStart + p;
            Mark(b);
            ++doc_.scanLine;
            return true;
        }
    }

    // --- list item -----------------------------------------------------------
    {
        const size_t indent = LeadingSpaces(raw);
        size_t p = indent;
        bool ordered = false, task = false, list = false;
        if (p < raw.size() && (raw[p] == '-' || raw[p] == '+' || raw[p] == '*')) {
            if (p + 1 < raw.size() && (raw[p + 1] == ' ' || raw[p + 1] == '\t')) {
                list = true; p += 2;
            }
        } else if (p < raw.size() && std::isdigit(static_cast<unsigned char>(raw[p]))) {
            size_t q = p;
            while (q < raw.size() && std::isdigit(static_cast<unsigned char>(raw[q]))) ++q;
            if (q < raw.size() && (raw[q] == '.' || raw[q] == ')') &&
                q + 1 < raw.size() && raw[q + 1] == ' ') {
                ordered = true; list = true; p = q + 2;
            }
        }
        if (list) {
            if (p + 2 < raw.size() && raw[p] == '[' && raw[p + 2] == ']' &&
                (raw[p + 1] == ' ' || raw[p + 1] == 'x' || raw[p + 1] == 'X')) {
                task = true;
                Block b;
                b.kind = BlockKind::Task;
                b.level = static_cast<int>(indent / 2);
                b.taskDone = raw[p + 1] != ' ';
                b.lineBegin = line; b.lineEnd = line + 1;
                b.start = lineStart; b.end = after;
                b.contentStart = lineStart + p + 4;
                Mark(b);
                ++doc_.scanLine;
                return true;
            }
            Block b;
            b.kind = ordered ? BlockKind::Ordered : BlockKind::Bullet;
            b.level = static_cast<int>(indent / 2);
            b.lineBegin = line; b.lineEnd = line + 1;
            b.start = lineStart; b.end = after;
            b.contentStart = lineStart + p;
            Mark(b);
            ++doc_.scanLine;
            return true;
        }
    }

    // --- footnote definition -------------------------------------------------
    // "[^label]: text" is collected as its own block. The ordinal shown in the
    // preview comes from the order definitions appear in, so [^2] lands after
    // [^1] without the author having to lay out the numbers by hand.
    {
        const size_t indent = LeadingSpaces(raw);
        if (indent + 3 < raw.size() && raw[indent] == '[' && raw[indent + 1] == '^') {
            const size_t close = raw.find(']', indent + 2);
            if (close != std::string::npos && close > indent + 2 &&
                close + 1 < raw.size() && raw[close + 1] == ':') {
                Block b;
                b.kind = BlockKind::Footnote;
                b.label = raw.substr(indent + 2, close - indent - 2);
                b.lineBegin = line; b.lineEnd = line + 1;
                b.start = lineStart; b.end = after;
                size_t p = close + 2;
                while (p < raw.size() && (raw[p] == ' ' || raw[p] == '\t')) ++p;
                b.contentStart = lineStart + p;
                Mark(b);
                ++doc_.scanLine;
                return true;
            }
        }
    }

    // --- paragraph -----------------------------------------------------------
    Block b;
    b.kind = BlockKind::Paragraph;
    b.lineBegin = line; b.lineEnd = line + 1;
    b.start = lineStart; b.end = after;
    b.contentStart = lineStart + LeadingSpaces(raw);
    Mark(b);
    ++doc_.scanLine;
    return true;
}

} // namespace jrim
