// SPDX-License-Identifier: MIT
// Chunked UTF-8 text buffer with an O(log n) line index.
// Inspired by velora's TextBuffer: 4 KiB chunks + per-chunk newline offsets
// + prefix counts. Editing rebuilds only the chunks the edit touches; the
// untouched chunks are shared through shared_ptr, so a 100 MB file is never
// copied wholesale after the initial load and snapshots are cheap.
#pragma once

#include <cstdint>
#include <iosfwd>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace jrim {

// Immutable once constructed: Edit() always allocates fresh chunks and never
// mutates existing ones, so snapshots can share them without copying bytes.
struct Chunk {
    std::string bytes;
    std::vector<uint32_t> nl;   // newline offsets relative to bytes[0]
};

// Cheap view of a buffer: shares chunks with the live buffer and with other
// snapshots. Copying it costs O(#chunks) pointers, not O(#bytes).
struct BufferSnapshot {
    std::vector<std::shared_ptr<Chunk>> chunks;
    std::vector<uint64_t> starts;    // byte offset of each chunk
    std::vector<size_t> nlBefore;    // newlines in all preceding chunks
    size_t size = 0;
    size_t charCount = 0;
    size_t lineCount = 1;

    std::string Text() const;                // materialises the whole buffer
    bool WriteTo(std::ostream& out) const;   // streams chunk by chunk, no copy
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

    // Rebuilds the chunks from a contiguous byte range (mapped file / string)
    // without requiring an owning std::string.
    void AssignRange(const char* data, size_t len);

    std::string Slice(size_t off, size_t len) const;
    std::string Line(size_t line) const;      // excludes the trailing '\n'
    // Zero-copy view of a line while it lives inside one chunk (the common
    // case); a line straddling a chunk boundary is copied into `scratch`.
    // Valid while the buffer is not edited.
    std::string_view LineView(size_t line, std::string& scratch) const;
    // Same for an arbitrary byte range already resolved by the caller.
    std::string_view RangeView(size_t begin, size_t end, std::string& scratch) const;
    // Returns '\0' for an offset outside the buffer; it never synthesises a
    // newline, so a bogus caller fails visibly instead of silently reading text.
    char At(size_t off) const;
    size_t PrevCodePoint(size_t off) const;
    size_t NextCodePoint(size_t off) const;
    // Snaps an offset down to the start of its UTF-8 sequence. Display and clipboard
    // paths go through this so a caret that landed mid-sequence can never make
    // Slice() emit a truncated code point.
    size_t AlignDown(size_t off) const;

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

    // Shares the current chunks without copying bytes; Restore() installs a
    // snapshot back into this buffer in O(#chunks).
    std::shared_ptr<const BufferSnapshot> Snapshot() const;
    void Restore(const std::shared_ptr<const BufferSnapshot>& snapshot);

    // Streams the whole buffer to `out` without materialising it first.
    bool WriteTo(std::ostream& out) const;

private:
    void Reindex();
    void AppendChunks(const std::string& text);
    size_t ChunkOf(size_t off) const;

    std::vector<std::shared_ptr<Chunk>> chunks_;
    std::vector<uint64_t> starts_;   // byte offset of each chunk
    std::vector<size_t> nlBefore_;   // newlines in all preceding chunks
    size_t size_ = 0;
    size_t charCount_ = 0;
    size_t lineCount_ = 1;
    // Last-hit hints for the two binary searches; sequential line / offset
    // walks (parser, paint, search) then stay O(1) amortised. They are only
    // caches: an out-of-range or stale hint falls back to the full search.
    mutable size_t lineHint_ = 0;
    mutable size_t chunkHint_ = 0;
};

} // namespace jrim
