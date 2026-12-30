// SPDX-License-Identifier: MIT
#include "Table.h"

#include <algorithm>

#include "Core.h"

namespace jrim {
namespace {

std::vector<std::wstring> SplitRow(const std::string& line, size_t maxCells = 0) {
    std::wstring w = wui::Utf8ToWide(line);
    const size_t first = w.find(L'|');
    if (first == std::wstring::npos) return {};
    const size_t last = w.rfind(L'|');
    // Edge pipes are borders, not empty cells. Text before the first pipe (or
    // after the last) is a real cell: `1|2|` has two cells, not one.
    bool leadingBorder = true;
    for (size_t i = 0; i < first; ++i) {
        if (w[i] != L' ') { leadingBorder = false; break; }
    }
    const size_t a = leadingBorder ? first + 1 : 0;
    size_t b = w.size();
    if (last >= a) {
        bool trailingBorder = true;
        for (size_t i = last + 1; i < w.size(); ++i) {
            if (w[i] != L' ') { trailingBorder = false; break; }
        }
        if (trailingBorder) b = last;
    }
    std::vector<std::wstring> cells;
    std::wstring cell;
    size_t codeTicks = 0;
    bool truncated = false;
    for (size_t i = a; i < b; ++i) {
        if (w[i] == L'`') {
            size_t runEnd = i;
            while (runEnd < b && w[runEnd] == L'`') ++runEnd;
            const size_t run = runEnd - i;
            if (codeTicks == 0) codeTicks = run;
            else if (run == codeTicks) codeTicks = 0;
            cell.append(run, L'`');
            i = runEnd - 1;
            continue;
        }
        if (w[i] == L'|' && codeTicks != 0) {
            // GFM unescapes pipes inside code spans before cell splitting so a
            // literal '|' survives without ending the cell.
            size_t slashes = 0;
            for (size_t k = i; k > a && w[k - 1] == L'\\'; --k) ++slashes;
            if (slashes % 2 == 1) {
                if (!cell.empty() && cell.back() == L'\\') cell.pop_back();
                cell.push_back(L'|');
                continue;
            }
        }
        if (w[i] == L'|' && codeTicks == 0) {
            size_t slashes = 0;
            for (size_t k = i; k > a && w[k - 1] == L'\\'; --k) ++slashes;
            if (slashes % 2 == 1) {
                cell.push_back(w[i]);
                continue;
            }
            if (maxCells != 0 && cells.size() + 1 >= maxCells) {
                // Already holding the last allowed cell: ignore the rest of
                // the row instead of allocating thousands of extra cells.
                cells.push_back(cell);
                cell.clear();
                truncated = true;
                break;
            }
            cells.push_back(cell);
            cell.clear();
        } else {
            cell.push_back(w[i]);
        }
    }
    if (!truncated) cells.push_back(cell);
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

TableData ParseTable(const std::string& markdown, size_t maxColumns) {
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
    t.header = SplitRow(lines[0], maxColumns);
    const auto delim = SplitRow(lines.size() > 1 ? lines[1] : std::string{}, maxColumns);
    for (const auto& c : delim) {
        if (!c.empty() && c.front() == L':' && c.back() == L':') t.align.push_back(0);
        else if (!c.empty() && c.back() == L':') t.align.push_back(1);
        else t.align.push_back(-1);
    }
    for (size_t i = 2; i < lines.size(); ++i) {
        if (lines[i].find('|') == std::string::npos) continue;
        t.rows.push_back(SplitRow(lines[i], maxColumns));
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

std::string MakeTableSkeleton(size_t columns, size_t bodyRows) {
    columns = std::max<size_t>(1, columns);
    TableData t;
    for (size_t c = 0; c < columns; ++c) t.header.push_back(L"列" + std::to_wstring(c + 1));
    t.align.assign(columns, -1);
    for (size_t r = 0; r < bodyRows; ++r) t.rows.emplace_back(columns, L"");
    return SerializeTable(t);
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

void TableCellRange::Normalize() {
    if (row0 > row1) std::swap(row0, row1);
    if (col0 > col1) std::swap(col0, col1);
}

namespace {

std::vector<std::wstring>* VisualRow(TableData& t, size_t row) {
    return row == 0 ? &t.header : &t.rows[row - 1];
}

const std::vector<std::wstring>* VisualRow(const TableData& t, size_t row) {
    return row == 0 ? &t.header : &t.rows[row - 1];
}

std::wstring CleanCell(std::wstring value) {
    for (wchar_t& ch : value) {
        if (ch == L'|') ch = L'｜'; // a raw pipe would split the Markdown cell
        else if (ch == L'\r' || ch == L'\n') ch = L' ';
    }
    return value;
}

void EnsureGrid(TableData& t, size_t visualRows, size_t cols) {
    while (t.header.size() < cols) InsertColumn(t, t.header.size(), false);
    while (t.rows.size() < visualRows) t.rows.emplace_back(t.header.size(), L"");
    for (auto& row : t.rows) row.resize(t.header.size());
}

} // namespace

std::wstring TableRangeToTsv(const TableData& t, TableCellRange range) {
    if (t.header.empty()) return {};
    range.Normalize();
    const size_t maxRow = t.rows.size();
    range.row0 = std::min(range.row0, maxRow);
    range.row1 = std::min(range.row1, maxRow);
    range.col0 = std::min(range.col0, t.header.size() - 1);
    range.col1 = std::min(range.col1, t.header.size() - 1);
    std::wstring out;
    for (size_t r = range.row0; r <= range.row1; ++r) {
        if (r > range.row0) out.push_back(L'\n');
        const auto& cells = *VisualRow(t, r);
        for (size_t c = range.col0; c <= range.col1; ++c) {
            if (c > range.col0) out.push_back(L'\t');
            if (c < cells.size()) out += cells[c];
        }
    }
    return out;
}

TableCellRange PasteTableTsv(TableData& t, size_t row, size_t col,
                             const std::wstring& text) {
    std::vector<std::wstring> lines;
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t nl = text.find(L'\n', pos);
        std::wstring line = text.substr(pos, nl == std::wstring::npos
                                                 ? std::wstring::npos : nl - pos);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        lines.push_back(std::move(line));
        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }
    // Spreadsheet clipboards terminate the last row with a newline; that is a
    // terminator, not an extra empty row to paste.
    if (lines.size() > 1 && lines.back().empty()) lines.pop_back();
    if (lines.empty()) return TableCellRange{row, col, row, col};

    std::vector<std::vector<std::wstring>> grid;
    size_t gridCols = 0;
    for (const auto& line : lines) {
        std::vector<std::wstring> cells;
        size_t start = 0;
        while (true) {
            const size_t tab = line.find(L'\t', start);
            cells.push_back(line.substr(start, tab == std::wstring::npos
                                                   ? std::wstring::npos : tab - start));
            if (tab == std::wstring::npos) break;
            start = tab + 1;
        }
        gridCols = std::max(gridCols, cells.size());
        grid.push_back(std::move(cells));
    }
    if (t.header.empty()) {
        t.header.emplace_back();
        t.align.push_back(-1);
    }
    row = std::min(row, t.rows.size());
    col = std::min(col, t.header.size());
    const size_t maxVisualRow = row + grid.size() - 1;
    EnsureGrid(t, maxVisualRow, col + gridCols);
    for (size_t r = 0; r < grid.size(); ++r) {
        auto* cells = VisualRow(t, row + r);
        for (size_t c = 0; c < grid[r].size(); ++c) {
            if (col + c < cells->size()) {
                (*cells)[col + c] = CleanCell(grid[r][c]);
            }
        }
    }
    return TableCellRange{row, col, row + grid.size() - 1, col + gridCols - 1};
}

ClipboardKind ClipboardKindOf(const std::wstring& text, bool copiedCells,
                              const std::wstring& copiedText) {
    if (!copiedText.empty() && text == copiedText) {
        return copiedCells ? ClipboardKind::Cells : ClipboardKind::Text;
    }
    // An outside program replaced the clipboard: tabs/newlines are the only
    // signal left that the user copied a range of spreadsheet cells.
    return text.find(L'\t') != std::wstring::npos ||
           text.find(L'\n') != std::wstring::npos
               ? ClipboardKind::Cells
               : ClipboardKind::Text;
}

void ClearTableRange(TableData& t, TableCellRange range) {
    if (t.header.empty()) return;
    range.Normalize();
    range.row0 = std::min(range.row0, t.rows.size());
    range.row1 = std::min(range.row1, t.rows.size());
    range.col0 = std::min(range.col0, t.header.size() - 1);
    range.col1 = std::min(range.col1, t.header.size() - 1);
    for (size_t r = range.row0; r <= range.row1; ++r) {
        auto* cells = VisualRow(t, r);
        for (size_t c = range.col0; c <= range.col1; ++c) {
            if (c < cells->size()) (*cells)[c].clear();
        }
    }
}

} // namespace jrim
