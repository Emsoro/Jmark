// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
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
};

struct Block {
    BlockKind kind = BlockKind::Paragraph;
    size_t lineBegin = 0;   // first line index
    size_t lineEnd = 0;     // one past last line index
    size_t start = 0;       // byte span [start,end)
    size_t end = 0;
    size_t contentStart = 0;// byte offset after the marker
    int level = 0;          // heading level, list depth or quote depth
    bool taskDone = false;
    std::string language;   // code fence info string
};

struct Doc {
    std::vector<Block> blocks;
    std::vector<int> lineToBlock;   // line -> block index, -1 when not parsed
    size_t scanLine = 0;            // next line to parse
    uint64_t revision = 0;          // incremented on every buffer edit

    void Reset(size_t lineCount) {
        blocks.clear();
        lineToBlock.assign(lineCount, -1);
        scanLine = 0;
        ++revision;
    }

    const Block* BlockForLine(size_t line) const {
        if (line >= lineToBlock.size()) return nullptr;
        const int i = lineToBlock[line];
        return i >= 0 && static_cast<size_t>(i) < blocks.size() ? &blocks[static_cast<size_t>(i)] : nullptr;
    }
};

} // namespace jrim
