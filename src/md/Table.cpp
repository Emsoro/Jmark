// SPDX-License-Identifier: MIT
#include "Table.h"

#include <algorithm>

#include "Core.h"

namespace jrim {
namespace {

std::vector<std::wstring> SplitRow(const std::string& line) {
    std::wstring w = wui::Utf8ToWide(line);
    const size_t first = w.find(L'|');
    const size_t last = w.rfind(L'|');
    if (first == std::wstring::npos) return {};
    const size_t a = first + 1;
    const size_t b = last > a ? last : w.size();
    std::vector<std::wstring> cells;
    std::wstring cell;
    for (size_t i = a; i < b; ++i) {
        if (w[i] == L'|') { cells.push_back(cell); cell.clear(); }
        else cell.push_back(w[i]);
    }
    cells.push_back(cell);
    for (auto& c : cells) {
        size_t s = 0, e = c.size();
        while (s < e && c[s] == L' ') ++s;
        while (e > s && c[e - 1] == L' ') --e;
        c = c.substr(s, e - s);
    }
    return cells;
}

bool IsDelimiter(const std::string& line) {
    const auto cells = SplitRow(line);
    if (cells.empty()) return false;
    bool dash = false;
    for (const auto& c : cells) {
        for (wchar_t ch : c) {
            if (ch == L'-') dash = true;
            else if (ch != L':') return false;
        }
    }
    return dash;
}

std::string AlignMarker(int a) {
    if (a < 0) return "---";
    if (a == 0) return ":---:";
    return "---:";
}

} // namespace

TableData ParseTable(const std::string& markdown) {
    TableData t;
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos <= markdown.size()) {
        const size_t nl = markdown.find('\n', pos);
        lines.push_back(markdown.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    if (lines.empty()) return t;
    t.header = SplitRow(lines[0]);
    const auto delim = SplitRow(lines.size() > 1 ? lines[1] : std::string{});
    for (const auto& c : delim) {
        if (!c.empty() && c.front() == L':' && c.back() == L':') t.align.push_back(0);
        else if (!c.empty() && c.back() == L':') t.align.push_back(1);
        else t.align.push_back(-1);
    }
    for (size_t i = 2; i < lines.size(); ++i) {
        if (lines[i].find('|') == std::string::npos) continue;
        t.rows.push_back(SplitRow(lines[i]));
    }
    const size_t width = t.header.size();
    t.align.resize(width, -1);
    for (auto& r : t.rows) r.resize(width);
    return t;
}

std::string SerializeTable(const TableData& t) {
    std::string out;
    auto emit = [&](const std::vector<std::wstring>& cells) {
        out += "|";
        for (size_t i = 0; i < t.header.size(); ++i) {
            out += " ";
            out += wui::WideToUtf8(i < cells.size() ? cells[i] : std::wstring{});
            out += " |";
        }
        out += "\n";
    };
    emit(t.header);
    out += "|";
    for (size_t i = 0; i < t.header.size(); ++i) {
        out += " " + AlignMarker(i < t.align.size() ? t.align[i] : -1) + " |";
    }
    out += "\n";
    for (const auto& row : t.rows) emit(row);
    return out;
}

void InsertRow(TableData& t, size_t index, bool above) {
    const size_t at = above ? index : std::min(index + 1, t.rows.size());
    t.rows.insert(t.rows.begin() + static_cast<std::ptrdiff_t>(at),
                  std::vector<std::wstring>(t.header.size()));
}

void DeleteRow(TableData& t, size_t index) {
    if (index < t.rows.size()) t.rows.erase(t.rows.begin() + static_cast<std::ptrdiff_t>(index));
}

void InsertColumn(TableData& t, size_t index, bool left) {
    const size_t at = left ? index : std::min(index + 1, t.header.size());
    t.header.insert(t.header.begin() + static_cast<std::ptrdiff_t>(at), L"");
    t.align.insert(t.align.begin() + static_cast<std::ptrdiff_t>(at), -1);
    for (auto& row : t.rows) {
        row.insert(row.begin() + static_cast<std::ptrdiff_t>(std::min(at, row.size())), L"");
    }
}

void DeleteColumn(TableData& t, size_t index) {
    if (index >= t.header.size()) return;
    t.header.erase(t.header.begin() + static_cast<std::ptrdiff_t>(index));
    if (index < t.align.size()) t.align.erase(t.align.begin() + static_cast<std::ptrdiff_t>(index));
    for (auto& row : t.rows) {
        if (index < row.size()) row.erase(row.begin() + static_cast<std::ptrdiff_t>(index));
    }
}

void SetColumnAlignment(TableData& t, size_t column, int align) {
    if (column < t.align.size()) t.align[column] = align;
}

} // namespace jrim
