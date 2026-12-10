// SPDX-License-Identifier: MIT
// Chunked UTF-8 text buffer with an O(log n) line index.
// Inspired by velora's TextBuffer: 4 KiB chunks + per-chunk newline offsets
// + prefix counts. Editing rebuilds only the touched chunks; a 100 MB file is
// never copied wholesale after the initial load.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace jrim {

struct Chunk {
    std::string bytes;
    std::vector<uint32_t> nl;   // newline offsets relative to chunk start
    uint32_t nlBefore = 0;      // newlines in all preceding chunks
};

class TextBuffer {
public:
    static constexpr size_t kChunkBytes = 4096;

    void Assign(std::string text);
    void Clear();

    size_t Size() const { return size_; }
    size_t CharCount() const { return charCount_; } // UTF-8 code points, cached
    bool Empty() const { return size_ == 0; }
    // Number of lines = number of '\n' + 1 (an empty buffer has one empty line).
    size_t LineCount() const { return lineCount_; }

    std::string Slice(size_t off, size_t len) const;
    std::string Line(size_t line) const;      // excludes the trailing '\n'
    char At(size_t off) const;
    size_t PrevCodePoint(size_t off) const;
    size_t NextCodePoint(size_t off) const;

    // Case-insensitive (ASCII) search across chunk boundaries. Returns npos when
    // no match exists at or after `from`; never materialises the whole buffer.
    size_t Find(size_t from, const std::string& needle) const;

    size_t LineStart(size_t line) const;      // byte offset of first byte of line
    size_t LineEnd(size_t line) const;        // byte offset of the '\n' (or Size())
    size_t LineOf(size_t off) const;          // line containing byte offset

    // Replaces [off, off+removeLen) with `insert`. Returns the first touched line.
    size_t Edit(size_t off, size_t removeLen, const std::string& insert);

    // Fast path for appending at EOF (streaming load / paste at end).
    void Append(const std::string& text);

private:
    void Reindex();
    size_t ChunkOf(size_t off) const;

    std::vector<Chunk> chunks_;
    std::vector<uint64_t> starts_;   // byte offset of each chunk
    size_t size_ = 0;
    size_t charCount_ = 0;
    size_t lineCount_ = 1;
};

} // namespace jrim
