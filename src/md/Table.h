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

TableData ParseTable(const std::string& markdown);
std::string SerializeTable(const TableData& table);

void InsertRow(TableData& t, size_t index, bool above);
void DeleteRow(TableData& t, size_t index);
void InsertColumn(TableData& t, size_t index, bool left);
void DeleteColumn(TableData& t, size_t index);
void SetColumnAlignment(TableData& t, size_t column, int align);

} // namespace jrim
