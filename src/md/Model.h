// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace jrim {

enum class BlockKind : uint8_t {
    Paragraph,
    Heading,
    Bullet,
    Ordered,
    Task,
    Quote,
    Code,
    Table,
    Math,
    HorizontalRule,
    Footnote,
    LinkDef,   // [label]: destination -- invisible, collected into Doc::linkDefs
    DetailsSummary, // <summary> header (or the <details> line carrying it)
    DetailsTag,     // bare <details> / </details> markup -- invisible
};

struct Block {
    BlockKind kind = BlockKind::Paragraph;
    size_t lineBegin = 0;   // first line index
    size_t lineEnd = 0;     // one past last line index
    size_t start = 0;       // byte span [start,end)
    size_t end = 0;
    size_t contentStart = 0;// byte offset after the marker
    int level = 0;          // heading level, list depth or quote depth
    int ordinal = 0;        // literal start number of an ordered list item
    bool taskDone = false;
    bool fenced = false;    // Code: opened by ``` / ~~~ rather than 4-space indent
    // > 0 when this block is content of a list item whose content column is
    // listCol (CommonMark container indent). Continuation lines indented to
    // that column belong to the list item, not to an indented code block.
    int listCol = 0;
    // Nesting depth of the enclosing list item when listCol > 0 (the list
    // item's own `level`). The preview indents such blocks to the item's text
    // column so a code block inside a list is not painted flush left.
    int listLevel = 0;
    std::string language;   // code fence info string
    std::string label;      // footnote label, without the [^ ] wrapper
    int details = -1;       // index into Doc::details, -1 when outside a group
    size_t summaryBegin = 0;// DetailsSummary: summary text byte range
    size_t summaryEnd = 0;
};

struct Doc {
    // A `<details> ... </details>` container. Inner markdown blocks stay
    // ordinary blocks (flagged with Block::details) so they keep their own
    // rendering and editing behaviour; the group only decides whether its body
    // rows are shown.
    struct DetailsGroup {
        size_t startLine = 0;   // line carrying the opening <details> tag
        size_t endLine = 0;     // one past the closing </details> line
        size_t summaryLine = 0; // line carrying the <summary> header
        bool hasSummary = false;
        bool open = false;      // expanded state (closed by default, like HTML)
    };
    std::vector<Block> blocks;
    std::vector<int> lineToBlock;   // line -> block index, -1 when not parsed
    std::vector<DetailsGroup> details;
    // Explicit open/closed overrides from clicks in the preview, keyed by the
    // group's opening line. Kept across incremental re-parses of the document.
    std::unordered_map<size_t, bool> detailsState;
    size_t scanLine = 0;            // next line to parse
    // Reference link definitions, keyed by the normalised label.
    std::unordered_map<std::string, std::string> linkDefs;
    uint64_t revision = 0;          // incremented on every buffer edit

    void Reset(size_t lineCount) {
        blocks.clear();
        linkDefs.clear();
        details.clear();
        detailsState.clear();
        lineToBlock.assign(lineCount, -1);
        scanLine = 0;
        ++revision;
    }

    const Block* BlockForLine(size_t line) const {
        if (line >= lineToBlock.size()) return nullptr;
        const int i = lineToBlock[line];
        if (i < 0 || static_cast<size_t>(i) >= blocks.size()) return nullptr;
        // The map is intentionally allowed to hold stale entries after an edit
        // (clearing a suffix of it would be O(document)); an entry only counts
        // when the block really still spans the line.
        const Block& b = blocks[static_cast<size_t>(i)];
        return line >= b.lineBegin && line < b.lineEnd ? &b : nullptr;
    }
};

} // namespace jrim
