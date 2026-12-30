// SPDX-License-Identifier: MIT
// Line scanner that produces block spans. Only the visible / budgeted prefix is
// materialised; the rest of a 100 MB document stays as raw lines.
#pragma once

#include <cstddef>

#include "Buffer.h"
#include "Model.h"

namespace jrim {

class Parser {
public:
    Parser(const TextBuffer& buffer, Doc& doc) : buffer_(buffer), doc_(doc) {}

    // Parses until maxLines lines or maxMs milliseconds are consumed.
    // Returns the number of lines consumed.
    size_t ParseMore(size_t maxLines, double maxMs);

    bool Done() const { return doc_.scanLine >= buffer_.LineCount(); }

    // Called after an edit that rewinds parsing: fence/table/math continuation
    // has to be re-discovered from the rewound position.
    void ResetContinuation() {
        activeCode_ = -1;
        activeIndentCode_ = -1;
        activeTable_ = -1;
        activeMath_ = -1;
        activeDetails_ = -1;
        pendingListCol_ = 0;
        pendingListLevel_ = 0;
        indentCodeBlankUntil_ = 0;
        indentCodeBlankMore_ = false;
    }

private:
    bool ParseOne();
    void Mark(Block& b);

    const TextBuffer& buffer_;
    Doc& doc_;
    int activeCode_ = -1;   // block index of an unterminated fence
    char fenceChar_ = 0;
    int fenceLen_ = 0;
    int activeIndentCode_ = -1; // block index of an open indented code block
    // Blank-line lookahead cache for the open indented code block: avoids
    // rescanning the same run of blank lines once per blank line (O(N^2)).
    size_t indentCodeBlankUntil_ = 0;
    bool indentCodeBlankMore_ = false;
    int activeTable_ = -1;  // block index of a table with more rows
    int activeMath_ = -1;   // block index of an unterminated $$ fence
    int activeDetails_ = -1; // index into doc_.details of the open group
    int pendingListCol_ = 0; // list content column inherited by the next block
    int pendingListLevel_ = 0; // list nesting level inherited with pendingListCol_
};

} // namespace jrim
