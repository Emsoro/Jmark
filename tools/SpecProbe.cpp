// SPDX-License-Identifier: MIT
// Headless adapter used by tools/spec_report.py. It reads Markdown from stdin,
// runs Jmark's real block + inline parser, and writes the visible text back in
// a tiny length-prefixed format so the report never has to guess at encoding.
#include "Buffer.h"
#include "Inline.h"
#include "Model.h"
#include "Parser.h"
#include "Table.h"

#include <algorithm>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

std::string Utf8FromWide(const std::wstring& text) {
    std::string out;
    auto append = [&](unsigned cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    };
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned cp = static_cast<unsigned>(text[i]);
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < text.size()) {
            const unsigned lo = static_cast<unsigned>(text[i + 1]);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        append(cp);
    }
    return out;
}

std::string StripClosingHashes(std::string text) {
    const auto rtrim = [](std::string& s) {
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
            s.pop_back();
        }
    };
    rtrim(text);
    size_t hashes = 0;
    while (hashes < text.size() && text[text.size() - 1 - hashes] == '#') ++hashes;
    if (hashes == 0) return text;
    const bool wholeLine = hashes == text.size();
    const bool spaced = !wholeLine && (text[text.size() - 1 - hashes] == ' ' ||
                                       text[text.size() - 1 - hashes] == '\t');
    if (!wholeLine && !spaced) return text;
    text.erase(text.size() - hashes);
    rtrim(text);
    return text;
}

std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' ||
                     s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool FenceLine(const std::string& s, char& ch, size_t& len) {
    const std::string t = Trim(s);
    if (t.size() < 3) return false;
    ch = t[0];
    if (ch != '`' && ch != '~') return false;
    len = t.find_first_not_of(ch);
    return len == std::string::npos;
}

bool ClosesFence(const std::string& opening, const std::string& line) {
    char openingChar = 0, lineChar = 0;
    size_t openingLen = 0, lineLen = 0;
    if (!FenceLine(opening, openingChar, openingLen)) return false;
    if (!FenceLine(line, lineChar, lineLen)) return false;
    return lineChar == openingChar && lineLen >= openingLen;
}

std::vector<std::string> SplitLines(const std::string& s) {
    std::vector<std::string> lines;
    size_t begin = 0;
    while (begin <= s.size()) {
        const size_t end = s.find('\n', begin);
        if (end == std::string::npos) {
            lines.push_back(s.substr(begin));
            break;
        }
        lines.push_back(s.substr(begin, end - begin));
        begin = end + 1;
    }
    if (!lines.empty() && lines.back().empty()) lines.pop_back();
    return lines;
}

std::string InlineText(const std::string& markdown, const jrim::InlineRefs& refs) {
    std::string out;
    for (const auto& span : jrim::ParseInline(markdown, &refs)) out += Utf8FromWide(span.text);
    return out;
}

std::string BlockText(const jrim::TextBuffer& buffer, const jrim::Block& b,
                      const jrim::InlineRefs& refs) {
    using jrim::BlockKind;
    if (b.kind == BlockKind::LinkDef || b.kind == BlockKind::HorizontalRule ||
        b.kind == BlockKind::DetailsTag) return {};
    if (b.kind == BlockKind::DetailsSummary) {
        if (b.summaryEnd > b.summaryBegin) {
            return InlineText(buffer.Slice(b.summaryBegin, b.summaryEnd - b.summaryBegin),
                              refs) + "\n";
        }
        return {};
    }

    if (b.kind == BlockKind::Table) {
        const auto table = jrim::ParseTable(buffer.Slice(b.start, b.end - b.start));
        std::string out;
        for (const auto& cell : table.header) out += InlineText(Utf8FromWide(cell), refs) + '\t';
        if (!table.header.empty()) out.push_back('\n');
        for (const auto& row : table.rows) {
            for (const auto& cell : row) out += InlineText(Utf8FromWide(cell), refs) + '\t';
            out.push_back('\n');
        }
        return out;
    }

    if (b.kind == BlockKind::Code) {
        std::string out;
        const std::string opening = b.lineBegin < buffer.LineCount()
            ? buffer.Line(b.lineBegin) : std::string();
        char fenceChar = 0;
        size_t fenceLen = 0;
        const bool fenced = FenceLine(opening, fenceChar, fenceLen);
        const size_t first = b.lineBegin + (fenced ? 1 : 0);
        for (size_t line = first; line < b.lineEnd; ++line) {
            const std::string raw = buffer.Line(line);
            if (fenced && ClosesFence(opening, raw)) continue;
            out += raw + '\n';
        }
        return out;
    }

    if (b.kind == BlockKind::Heading) {
        size_t to = b.end;
        if (b.lineEnd > b.lineBegin + 1 && b.lineEnd - 1 < buffer.LineCount()) {
            // Setext heading: the underline is a marker, not visible text.
            to = std::min(to, buffer.LineStart(b.lineEnd - 1));
        }
        const size_t from = std::min(b.contentStart, to);
        std::string source = buffer.Slice(from, to - from);
        for (char& ch : source) {
            if (ch == '\r' || ch == '\n') ch = ' ';
        }
        return InlineText(StripClosingHashes(std::move(source)), refs) + '\n';
    }

    if (b.kind == BlockKind::Math) {
        std::string out;
        const size_t from = std::min(b.contentStart, b.end);
        std::string src = buffer.Slice(from, b.end - from);
        for (const auto& line : SplitLines(src)) {
            std::string t = Trim(line);
            if (t.rfind("$$", 0) == 0) t.erase(0, 2);
            const size_t close = t.find("$$");
            if (close != std::string::npos) t.erase(close);
            if (!t.empty()) out += t + '\n';
        }
        return out;
    }

    std::string out;
    for (size_t line = b.lineBegin; line < b.lineEnd; ++line) {
        const size_t lineStart = buffer.LineStart(line);
        const size_t lineEnd = buffer.LineEnd(line);
        const size_t from = line == b.lineBegin ? std::max(b.contentStart, lineStart) : lineStart;
        if (from >= lineEnd) continue;
        out += InlineText(buffer.Slice(from, lineEnd - from), refs) + '\n';
    }
    return out;
}

void WriteField(const std::string& bytes) {
    std::cout << "JMSP1\n" << bytes.size() << '\n';
    std::cout.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    std::cout << '\n';
}

} // namespace

int main() {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::string input((std::istreambuf_iterator<char>(std::cin)),
                      std::istreambuf_iterator<char>());
    jrim::TextBuffer buffer;
    buffer.Assign(input);
    jrim::Doc doc;
    doc.Reset(buffer.LineCount());
    jrim::Parser parser(buffer, doc);
    parser.ParseMore(buffer.LineCount() + 1, 0.0);

    jrim::InlineRefs refs;
    refs.links = doc.linkDefs;
    size_t ordinal = 0;
    for (const auto& b : doc.blocks) {
        if (b.kind == jrim::BlockKind::Footnote) refs.footnotes[b.label] = ++ordinal;
    }

    std::string visible;
    for (const auto& b : doc.blocks) visible += BlockText(buffer, b, refs);
    WriteField(visible);
    return 0;
}
