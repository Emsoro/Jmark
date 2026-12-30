// SPDX-License-Identifier: MIT
#include "Parser.h"

#include "Inline.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstring>
#include <string_view>

namespace jrim {
namespace {

std::string_view TrimView(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

size_t LeadingSpaces(std::string_view s) {
    size_t n = 0;
    while (n < s.size() && s[n] == ' ') ++n;
    return n;
}

struct Indent {
    size_t bytes = 0;    // byte offset of the first non-whitespace character
    size_t columns = 0;  // visual columns after expanding tabs to 4-column stops
};

Indent LeadingIndent(std::string_view s) {
    Indent out;
    while (out.bytes < s.size() &&
           (s[out.bytes] == ' ' || s[out.bytes] == '\t')) {
        if (s[out.bytes] == ' ') {
            ++out.columns;
        } else {
            out.columns = (out.columns / 4 + 1) * 4;
        }
        ++out.bytes;
    }
    return out;
}

size_t LinkLabelClose(std::string_view s, size_t open) {
    for (size_t i = open; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() &&
            std::ispunct(static_cast<unsigned char>(s[i + 1]))) {
            ++i;
            continue;
        }
        if (s[i] == ']') return i;
    }
    return std::string::npos;
}

std::string UnescapeLabel(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() &&
            std::ispunct(static_cast<unsigned char>(s[i + 1]))) {
            ++i;
        }
        out.push_back(s[i]);
    }
    return out;
}

bool ParseLinkDefinition(const std::string& def, std::string& label, std::string& dest) {
    const size_t indent = LeadingSpaces(def);
    if (indent > 3 || indent + 2 >= def.size() || def[indent] != '[' ||
        def[indent + 1] == '^') return false;
    const size_t close = LinkLabelClose(def, indent + 1);
    if (close == std::string::npos || close <= indent + 1 ||
        close + 1 >= def.size() || def[close + 1] != ':') return false;
    label = NormaliseLabel(UnescapeLabel(def.substr(indent + 1, close - indent - 1)));
    if (label.empty()) return false;

    size_t p = close + 2;
    auto skipSpace = [&]() {
        while (p < def.size() && std::isspace(static_cast<unsigned char>(def[p]))) ++p;
    };
    skipSpace();
    if (p < def.size() && def[p] == '<') {
        const size_t end = def.find('>', p + 1);
        if (end == std::string_view::npos) return false;
        dest = std::string(def.substr(p + 1, end - p - 1));
        p = end + 1;
    } else {
        const size_t start = p;
        while (p < def.size() && !std::isspace(static_cast<unsigned char>(def[p]))) ++p;
        dest = std::string(def.substr(start, p - start));
    }
    if (dest.empty()) return false;

    skipSpace();
    if (p < def.size() && (def[p] == '"' || def[p] == '\'' || def[p] == '(')) {
        const char closer = def[p] == '(' ? ')' : def[p];
        const size_t end = def.find(closer, p + 1);
        if (end == std::string_view::npos) return false;
        p = end + 1;
    }
    skipSpace();
    return p == def.size();
}

bool LooksLikeListItem(std::string_view s, size_t p) {
    if (p >= s.size()) return false;
    const char c = s[p];
    if (c == '-' || c == '+' || c == '*') {
        return p + 1 < s.size() && (s[p + 1] == ' ' || s[p + 1] == '\t');
    }
    if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    size_t q = p;
    while (q < s.size() && std::isdigit(static_cast<unsigned char>(s[q]))) ++q;
    return q < s.size() && (s[q] == '.' || s[q] == ')') &&
           q + 1 < s.size() && (s[q + 1] == ' ' || s[q + 1] == '\t');
}

bool IsHr(std::string_view s) {
    const std::string_view t = TrimView(s);
    if (t.size() < 3) return false;
    const char c = t[0];
    if (c != '-' && c != '*' && c != '_') return false;
    for (char ch : t) {
        if (ch != c && ch != ' ' && ch != '\t') return false;
    }
    return t.find_first_not_of(" \t") != std::string_view::npos;
}

bool IsSetext(std::string_view s, int& level) {
    const std::string_view t = TrimView(s);
    if (t.empty()) return false;
    const char c = t[0];
    if ((c != '=' && c != '-') || t.size() < 1) return false;
    for (char ch : t) if (ch != c) return false;
    level = c == '=' ? 1 : 2;
    return true;
}

std::vector<std::string> SplitTableRow(std::string_view s) {
    const std::string_view t = TrimView(s);
    if (t.find('|') == std::string_view::npos) return {};
    const bool leading = t.front() == '|';
    const bool trailing = t.back() == '|';
    const size_t begin = leading ? 1 : 0;
    const size_t end = trailing ? t.size() - 1 : t.size();
    std::vector<std::string> cells;
    std::string cell;
    for (size_t i = begin; i < end; ++i) {
        if (t[i] == '|') {
            size_t slashes = 0;
            for (size_t k = i; k > begin && t[k - 1] == '\\'; --k) ++slashes;
            if (slashes % 2 == 1) {
                cell.push_back(t[i]);
                continue;
            }
            cells.emplace_back(TrimView(cell).data(), TrimView(cell).size());
            cell.clear();
        } else {
            cell.push_back(t[i]);
        }
    }
    cells.emplace_back(TrimView(cell).data(), TrimView(cell).size());
    return cells;
}

bool IsTableDelimiter(std::string_view s, size_t& columns) {
    const auto cells = SplitTableRow(s);
    if (cells.empty()) return false;
    columns = cells.size();
    for (const auto& cell : cells) {
        size_t i = 0;
        if (i < cell.size() && cell[i] == ':') ++i;
        const size_t dashBegin = i;
        while (i < cell.size() && cell[i] == '-') ++i;
        if (i == dashBegin) return false;
        if (i < cell.size() && cell[i] == ':') ++i;
        if (i != cell.size()) return false;
    }
    return true;
}

bool StartsWithFence(std::string_view s, char& ch, int& len) {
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

char AsciiLower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool EqualsFoldAt(std::string_view s, size_t at, const char* word) {
    size_t i = 0;
    while (word[i]) {
        if (at + i >= s.size() || AsciiLower(s[at + i]) != word[i]) return false;
        ++i;
    }
    return true;
}

// Matches an opening tag `<name ...>` at `at`, ignoring ASCII case. The tag
// name must end at '>', '/' or whitespace so `<details>` never matches `<d>`.
bool OpenTagAt(std::string_view s, size_t at, const char* name, size_t& end) {
    if (at >= s.size() || s[at] != '<') return false;
    if (at + 1 >= s.size() || s[at + 1] == '/' || s[at + 1] == '!' || s[at + 1] == '?')
        return false;
    if (!EqualsFoldAt(s, at + 1, name)) return false;
    const size_t after = at + 1 + std::strlen(name);
    if (after < s.size() && s[after] != '>' && s[after] != '/' &&
        !std::isspace(static_cast<unsigned char>(s[after]))) return false;
    const size_t close = s.find('>', after);
    if (close == std::string_view::npos) return false;
    end = close + 1;
    return true;
}

bool CloseTagAt(std::string_view s, size_t at, const char* name, size_t& end) {
    if (at + 1 >= s.size() || s[at] != '<' || s[at + 1] != '/') return false;
    if (!EqualsFoldAt(s, at + 2, name)) return false;
    const size_t after = at + 2 + std::strlen(name);
    if (after < s.size() && s[after] != '>' &&
        !std::isspace(static_cast<unsigned char>(s[after]))) return false;
    const size_t close = s.find('>', after);
    if (close == std::string_view::npos) return false;
    end = close + 1;
    return true;
}

// Locates `<summary>text</summary>` starting at `from`, returning the text span
// as offsets into `line`. A missing closing tag runs to the end of the line.
bool FindSummary(std::string_view line, size_t from, size_t& textBegin, size_t& textEnd) {
    for (size_t at = from; at + 8 <= line.size(); ++at) {
        if (line[at] != '<') continue;
        size_t openEnd = 0;
        if (!OpenTagAt(line, at, "summary", openEnd)) continue;
        for (size_t closeAt = openEnd; closeAt + 10 <= line.size(); ++closeAt) {
            if (line[closeAt] != '<') continue;
            size_t closeEnd = 0;
            if (CloseTagAt(line, closeAt, "summary", closeEnd)) {
                textBegin = openEnd;
                textEnd = closeAt;
                return true;
            }
        }
        textBegin = openEnd;
        textEnd = line.size();
        return true;
    }
    return false;
}

// True when the opening tag at `tagStart` carries the boolean `open` attribute.
bool HasOpenAttribute(std::string_view line, size_t tagStart) {
    size_t p = tagStart + 1;
    while (p < line.size() && (std::isalnum(static_cast<unsigned char>(line[p])) ||
                               line[p] == '-' || line[p] == ':')) ++p;
    while (p < line.size() && line[p] != '>') {
        while (p < line.size() &&
               (std::isspace(static_cast<unsigned char>(line[p])) || line[p] == '/')) ++p;
        const size_t begin = p;
        while (p < line.size() && (std::isalnum(static_cast<unsigned char>(line[p])) ||
                                   line[p] == '-' || line[p] == '_')) ++p;
        if (p - begin == 4 && EqualsFoldAt(line, begin, "open")) {
            size_t q = p;
            while (q < line.size() && std::isspace(static_cast<unsigned char>(line[q]))) ++q;
            if (q >= line.size() || line[q] != '=') return true;
        }
        while (p < line.size() && line[p] != '>' &&
               !std::isspace(static_cast<unsigned char>(line[p]))) ++p;
    }
    return false;
}

} // namespace

void Parser::Mark(Block& b) {
    if (b.details < 0 && activeDetails_ >= 0) b.details = activeDetails_;
    if (b.listCol == 0 && pendingListCol_ > 0) {
        b.listCol = pendingListCol_;
        b.listLevel = pendingListLevel_;
    }
    const int index = static_cast<int>(doc_.blocks.size());
    doc_.blocks.push_back(std::move(b));
    const Block& stored = doc_.blocks.back();
    for (size_t l = stored.lineBegin; l < stored.lineEnd && l < doc_.lineToBlock.size(); ++l) {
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
    const size_t lineStart = buffer_.LineStart(line);
    const size_t after = buffer_.LineStart(line + 1);
    const size_t lineCount = buffer_.LineCount();
    const size_t lineEnd = line + 1 >= lineCount ? buffer_.Size()
                                                 : (after > 0 ? after - 1 : 0);
    std::string scratch;
    const std::string_view raw = buffer_.RangeView(lineStart, lineEnd, scratch);
    const std::string_view trimmed = TrimView(raw);

    // An open <details> group spans every line until its closing tag, including
    // blank lines and fenced code that return before the tag checks below.
    if (activeDetails_ >= 0 && static_cast<size_t>(activeDetails_) < doc_.details.size()) {
        doc_.details[static_cast<size_t>(activeDetails_)].endLine = line + 1;
    }

    // --- fenced code continuation -------------------------------------------
    if (activeCode_ >= 0) {
        Block& b = doc_.blocks[static_cast<size_t>(activeCode_)];
        bool closes = false;
        char c = 0; int n = 0;
        if (StartsWithFence(raw, c, n) && c == fenceChar_ && n >= fenceLen_ &&
            TrimView(raw.substr(LeadingSpaces(raw) + n)).empty()) closes = true;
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

    // --- indented code continuation ------------------------------------------
    // Consecutive four-column-indented lines are one indented code block, not
    // one block per line (CommonMark): a run of them, with blank lines between,
    // used to paint as a stack of separate grey boxes. Blank lines are kept
    // only when another indented line follows; trailing blanks end the block.
    if (activeIndentCode_ >= 0) {
        Block& b = doc_.blocks[static_cast<size_t>(activeIndentCode_)];
        const auto continuesCode = [&](std::string_view s) {
            const Indent ind = LeadingIndent(s);
            if (ind.columns < 4 || ind.bytes >= s.size()) return false;
            if (b.listCol > 0) {
                if (ind.columns < static_cast<size_t>(b.listCol) ||
                    ind.columns - static_cast<size_t>(b.listCol) < 4) return false;
            }
            return !LooksLikeListItem(s, ind.bytes);
        };
        if (trimmed.empty()) {
            bool more = false;
            if (line < indentCodeBlankUntil_) {
                more = indentCodeBlankMore_;
            } else {
                size_t next = line + 1;
                for (; next < lineCount; ++next) {
                    const std::string peek = buffer_.Line(next);
                    if (TrimView(peek).empty()) continue;
                    more = continuesCode(peek);
                    break;
                }
                indentCodeBlankUntil_ = next;
                indentCodeBlankMore_ = more;
            }
            if (more) {
                b.lineEnd = line + 1;
                b.end = after;
                if (line < doc_.lineToBlock.size()) doc_.lineToBlock[line] = activeIndentCode_;
                ++doc_.scanLine;
                return true;
            }
            activeIndentCode_ = -1;
            indentCodeBlankUntil_ = 0;
            ++doc_.scanLine;
            return true;
        }
        if (continuesCode(raw)) {
            b.lineEnd = line + 1;
            b.end = after;
            if (line < doc_.lineToBlock.size()) doc_.lineToBlock[line] = activeIndentCode_;
            ++doc_.scanLine;
            return true;
        }
        activeIndentCode_ = -1;
        indentCodeBlankUntil_ = 0;
    }

    if (trimmed.empty()) { ++doc_.scanLine; return true; }

    // A list item keeps a content column (its marker width plus the item's
    // indentation). Lines indented to at least that column continue the item,
    // so four leading spaces there are ordinary indentation, not an indented
    // code block: CommonMark only treats four columns *beyond* the list
    // content column as code. The context rides on the previous block, so a
    // rewind after an edit re-derives it without extra parser state.
    {
        const Indent lead = LeadingIndent(raw);
        const Block* prevBlock = doc_.blocks.empty() ? nullptr : &doc_.blocks.back();
        const int prevListCol = prevBlock ? prevBlock->listCol : 0;
        const bool insideList =
            prevListCol > 0 && lead.columns >= static_cast<size_t>(prevListCol);
        pendingListCol_ = insideList ? prevListCol : 0;
        pendingListLevel_ = insideList ? prevBlock->listLevel : 0;
    }

    // --- <details> / <summary> markup ---------------------------------------
    {
        size_t tagAt = 0;
        while (tagAt < raw.size() && std::isspace(static_cast<unsigned char>(raw[tagAt]))) {
            ++tagAt;
        }
        size_t tagEnd = 0;
        if (activeDetails_ >= 0) {
            if (CloseTagAt(raw, tagAt, "details", tagEnd)) {
                Block b;
                b.kind = BlockKind::DetailsTag;
                b.lineBegin = line; b.lineEnd = line + 1;
                b.start = lineStart; b.end = after;
                b.contentStart = lineStart + tagAt;
                Mark(b);
                activeDetails_ = -1;
                ++doc_.scanLine;
                return true;
            }
            Doc::DetailsGroup& group = doc_.details[static_cast<size_t>(activeDetails_)];
            if (!group.hasSummary && OpenTagAt(raw, tagAt, "summary", tagEnd)) {
                size_t textBegin = 0, textEnd = 0;
                if (FindSummary(raw, tagAt, textBegin, textEnd)) {
                    Block b;
                    b.kind = BlockKind::DetailsSummary;
                    b.lineBegin = line; b.lineEnd = line + 1;
                    b.start = lineStart; b.end = after;
                    b.summaryBegin = lineStart + textBegin;
                    b.summaryEnd = lineStart + textEnd;
                    b.contentStart = b.summaryBegin;
                    Mark(b);
                    group.summaryLine = line;
                    group.hasSummary = true;
                    ++doc_.scanLine;
                    return true;
                }
            }
        } else if (OpenTagAt(raw, tagAt, "details", tagEnd)) {
            Doc::DetailsGroup group;
            group.startLine = line;
            group.endLine = line + 1;
            const auto stored = doc_.detailsState.find(line);
            group.open = stored != doc_.detailsState.end() ? stored->second
                                                           : HasOpenAttribute(raw, tagAt);
            doc_.details.push_back(group);
            activeDetails_ = static_cast<int>(doc_.details.size() - 1);
            size_t summaryBegin = 0, summaryEnd = 0;
            if (FindSummary(raw, tagEnd, summaryBegin, summaryEnd)) {
                Block b;
                b.kind = BlockKind::DetailsSummary;
                b.lineBegin = line; b.lineEnd = line + 1;
                b.start = lineStart; b.end = after;
                b.summaryBegin = lineStart + summaryBegin;
                b.summaryEnd = lineStart + summaryEnd;
                b.contentStart = b.summaryBegin;
                Mark(b);
                Doc::DetailsGroup& opened = doc_.details.back();
                opened.summaryLine = line;
                opened.hasSummary = true;
            } else {
                Block b;
                b.kind = BlockKind::DetailsTag;
                b.lineBegin = line; b.lineEnd = line + 1;
                b.start = lineStart; b.end = after;
                b.contentStart = lineStart + tagAt;
                Mark(b);
            }
            ++doc_.scanLine;
            return true;
        }
    }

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

    // --- indented code -------------------------------------------------------
    // CommonMark treats four visual columns of indentation as a code block.
    // A list marker after that indentation still belongs to the list parser.
    {
        const Indent indent = LeadingIndent(raw);
        const bool listContinuation = pendingListCol_ > 0 &&
            indent.columns >= static_cast<size_t>(pendingListCol_) &&
            indent.columns - static_cast<size_t>(pendingListCol_) < 4;
        if (indent.columns >= 4 && indent.bytes < raw.size() &&
            !LooksLikeListItem(raw, indent.bytes) && !listContinuation) {
            Block b;
            b.kind = BlockKind::Code;
            b.lineBegin = line; b.lineEnd = line + 1;
            b.start = lineStart; b.end = after;
            b.contentStart = lineStart + indent.bytes;
            Mark(b);
            activeIndentCode_ = static_cast<int>(doc_.blocks.size() - 1);
            indentCodeBlankUntil_ = 0;
            indentCodeBlankMore_ = false;
            ++doc_.scanLine;
            return true;
        }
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
    // CommonMark allows 0-3 leading spaces, a tab after the hashes, an empty
    // heading ("#"), and an optional closing run of '#' (stripped by the painter).
    {
        const size_t indent = LeadingSpaces(raw);
        if (indent <= 3) {
            size_t i = indent;
            while (i < raw.size() && raw[i] == '#') ++i;
            const size_t hashes = i - indent;
            if (hashes >= 1 && hashes <= 6 &&
                (i == raw.size() || raw[i] == ' ' || raw[i] == '\t')) {
                Block b;
                b.kind = BlockKind::Heading;
                b.level = static_cast<int>(hashes);
                b.lineBegin = line; b.lineEnd = line + 1;
                b.start = lineStart; b.end = after;
                b.contentStart = lineStart + i + (i < raw.size() ? 1 : 0);
                Mark(b);
                ++doc_.scanLine;
                return true;
            }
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
            b.fenced = true;
            b.language = std::string(TrimView(raw.substr(infoStart)));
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
    size_t delimiterColumns = 0;
    if (trimmed.find('|') != std::string_view::npos && line + 1 < buffer_.LineCount() &&
        IsTableDelimiter(buffer_.Line(line + 1), delimiterColumns) &&
        SplitTableRow(raw).size() == delimiterColumns) {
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
        const Indent indent = LeadingIndent(raw);
        size_t p = indent.bytes;
        bool ordered = false, task = false, list = false;
        int bOrdinal = 0;
        if (p < raw.size() && (raw[p] == '-' || raw[p] == '+' || raw[p] == '*')) {
            if (p + 1 < raw.size() && (raw[p + 1] == ' ' || raw[p + 1] == '\t')) {
                list = true; p += 2;
            }
        } else if (p < raw.size() && std::isdigit(static_cast<unsigned char>(raw[p]))) {
            size_t q = p;
            while (q < raw.size() && std::isdigit(static_cast<unsigned char>(raw[q]))) ++q;
            if (q < raw.size() && (raw[q] == '.' || raw[q] == ')') &&
                q + 1 < raw.size() && (raw[q + 1] == ' ' || raw[q + 1] == '\t')) {
                unsigned long ordinal = 0;
                for (size_t d = p; d < q; ++d) {
                    ordinal = std::min<unsigned long>(
                        100000, ordinal * 10 + static_cast<unsigned long>(raw[d] - '0'));
                }
                ordered = true; list = true; p = q + 2;
                bOrdinal = static_cast<int>(ordinal);
            }
        }
        if (list) {
            if (p + 2 < raw.size() && raw[p] == '[' && raw[p + 2] == ']' &&
                (raw[p + 1] == ' ' || raw[p + 1] == 'x' || raw[p + 1] == 'X')) {
                task = true;
                Block b;
                b.kind = BlockKind::Task;
                b.level = static_cast<int>(indent.columns / 2);
                b.listLevel = b.level;
                b.taskDone = raw[p + 1] != ' ';
                b.listCol = static_cast<int>(indent.columns + (p + 4 - indent.bytes));
                b.lineBegin = line; b.lineEnd = line + 1;
                b.start = lineStart; b.end = after;
                b.contentStart = lineStart + p + 4;
                Mark(b);
                ++doc_.scanLine;
                return true;
            }
            Block b;
            b.kind = ordered ? BlockKind::Ordered : BlockKind::Bullet;
            b.ordinal = bOrdinal;
            b.level = static_cast<int>(indent.columns / 2);
            b.listLevel = b.level;
            b.listCol = static_cast<int>(indent.columns + (p - indent.bytes));
            b.lineBegin = line; b.lineEnd = line + 1;
            b.start = lineStart; b.end = after;
            b.contentStart = lineStart + p;
            Mark(b);
            ++doc_.scanLine;
            return true;
        }
    }

    // --- link reference definition ------------------------------------------
    // "[label]: destination \"title\"" is invisible in the preview but makes
    // [text][label] and [text] resolve. The definition may span a few lines;
    // all of them become one invisible block so the line map follows edits.
    // Cheap '[' guard first: the overwhelming majority of lines are ordinary
    // paragraphs and must not pay for building a candidate definition.
    {
        const size_t bracket = LeadingSpaces(raw);
        if (bracket <= 3 && bracket + 1 < raw.size() && raw[bracket] == '[' &&
            raw[bracket + 1] != '^') {
            std::string def(raw);
            for (size_t extra = 0; extra < 3 && line + extra < buffer_.LineCount(); ++extra) {
                if (extra > 0) {
                    if (TrimView(buffer_.Line(line + extra)).empty()) break;
                    def.push_back('\n');
                    def += buffer_.Line(line + extra);
                }
                std::string label, dest;
                if (ParseLinkDefinition(def, label, dest)) {
                    const size_t used = extra + 1;
                    const size_t blockEnd = buffer_.LineStart(line + used);
                    if (!doc_.linkDefs.count(label)) doc_.linkDefs[label] = dest;
                    Block b;
                    b.kind = BlockKind::LinkDef;
                    b.lineBegin = line; b.lineEnd = line + used;
                    b.start = lineStart; b.end = blockEnd;
                    b.contentStart = blockEnd;
                    Mark(b);
                    doc_.scanLine += used;
                    return true;
                }
            }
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
                b.label = std::string(raw.substr(indent + 2, close - indent - 2));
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
