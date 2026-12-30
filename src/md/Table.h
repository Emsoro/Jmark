// SPDX-License-Identifier: MIT
// Table data model and Markdown round-trip. Editing is pure data; the caller
// writes the serialised table back into the TextBuffer in one edit.
#pragma once

#include <string>
#include <vector>

namespace jrim {

struct TableData {
    std::vector<std::wstring> header;
    std::vector<std::vector<std::wstring>> rows;
    std::vector<int> align; // -1 = left, 0 = centre, 1 = right
};

// `maxColumns` > 0 caps the parsed header/body width; preview painting uses
// this so a pathological row with thousands of pipes cannot allocate an
// unbounded grid. Editing passes 0 (no cap).
TableData ParseTable(const std::string& markdown, size_t maxColumns = 0);
std::string SerializeTable(const TableData& table);
// A ready-to-edit Markdown grid (one header row plus `bodyRows` empty rows).
std::string MakeTableSkeleton(size_t columns, size_t bodyRows);

void InsertRow(TableData& t, size_t index, bool above);
void DeleteRow(TableData& t, size_t index);
void InsertColumn(TableData& t, size_t index, bool left);
void DeleteColumn(TableData& t, size_t index);
void SetColumnAlignment(TableData& t, size_t column, int align);

// Visual cell coordinates: row 0 is the header row, 1..N are body rows.
struct TableCellRange {
    size_t row0 = 0;
    size_t col0 = 0;
    size_t row1 = 0;
    size_t col1 = 0;

    void Normalize();
};

// Copies the cells inside `range` as tab-separated text (rows joined by '\n').
std::wstring TableRangeToTsv(const TableData& t, TableCellRange range);
// Writes a TSV grid into the table starting at visual cell (row, col),
// expanding columns and body rows when the pasted grid is larger. Returns the
// range that was actually written.
TableCellRange PasteTableTsv(TableData& t, size_t row, size_t col,
                             const std::wstring& text);
// Empties every cell inside `range`.
void ClearTableRange(TableData& t, TableCellRange range);

// Which kind of paste a clipboard value represents. Copying characters inside
// one cell stores plain text; copying a cell range stores TSV. Comparing `text`
// with the snapshot from our own copy keeps a later external copy from being
// mistaken for a grid just because it happens to contain a tab or newline.
enum class ClipboardKind : unsigned char { Text, Cells };
ClipboardKind ClipboardKindOf(const std::wstring& text, bool copiedCells,
                              const std::wstring& copiedText);

} // namespace jrim
