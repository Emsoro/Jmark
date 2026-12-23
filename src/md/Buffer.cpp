// SPDX-License-Identifier: MIT
#include "Buffer.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ostream>
#include <utility>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define JMARK_SSE2 1
#endif

namespace jrim {
namespace {

// Non-continuation UTF-8 bytes = code point count. Large files are scanned a
// vector at a time; the scalar tail handles short lines and odd lengths.
size_t CountCharsFast(const char* p, size_t n) {
    size_t cont = 0;
    size_t i = 0;
#ifdef JMARK_SSE2
    const __m128i mask = _mm_set1_epi8(static_cast<char>(0xC0));
    const __m128i contByte = _mm_set1_epi8(static_cast<char>(0x80));
    static constexpr unsigned char kPop8[256] = {
        0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4,1,2,2,3,2,3,3,4,2,3,3,4,3,4,4,5,
        1,2,2,3,2,3,3,4,2,3,3,4,3,4,4,5,2,3,3,4,3,4,4,5,3,4,4,5,4,5,5,6,
        1,2,2,3,2,3,3,4,2,3,3,4,3,4,4,5,2,3,3,4,3,4,4,5,3,4,4,5,4,5,5,6,
        2,3,3,4,3,4,4,5,3,4,4,5,4,5,5,6,3,4,4,5,4,5,5,6,4,5,5,6,5,6,6,7,
        1,2,2,3,2,3,3,4,2,3,3,4,3,4,4,5,2,3,3,4,3,4,4,5,3,4,4,5,4,5,5,6,
        2,3,3,4,3,4,4,5,3,4,4,5,4,5,5,6,3,4,4,5,4,5,5,6,4,5,5,6,5,6,6,7,
        2,3,3,4,3,4,4,5,3,4,4,5,4,5,5,6,3,4,4,5,4,5,5,6,4,5,5,6,5,6,6,7,
        3,4,4,5,4,5,5,6,4,5,5,6,5,6,6,7,4,5,5,6,5,6,6,7,5,6,6,7,6,7,7,8};
    for (; i + 16 <= n; i += 16) {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
        const __m128i isCont = _mm_cmpeq_epi8(_mm_and_si128(v, mask), contByte);
        const int bits = _mm_movemask_epi8(isCont);
        cont += static_cast<size_t>(kPop8[bits & 0xFF] + kPop8[(bits >> 8) & 0xFF]);
    }
#endif
    for (; i < n; ++i) {
        if ((static_cast<unsigned char>(p[i]) & 0xC0) == 0x80) ++cont;
    }
    return n - cont;
}

size_t CountCharsIn(const Chunk& c, size_t from, size_t to) {
    to = std::min(to, c.bytes.size());
    size_t n = 0;
    for (size_t i = from; i < to; ++i) {
        if ((static_cast<unsigned char>(c.bytes[i]) & 0xC0) != 0x80) ++n;
    }
    return n;
}

// Number of newline offsets strictly below `limit`.
size_t NewlinesBefore(const std::vector<uint32_t>& nl, size_t limit) {
    return static_cast<size_t>(
        std::lower_bound(nl.begin(), nl.end(), static_cast<uint32_t>(limit)) - nl.begin());
}

size_t SplitInto(const std::string& text, size_t begin, size_t end, std::vector<Chunk>& out) {
    Chunk c;
    c.bytes.assign(text, begin, end - begin);
    const size_t chars = CountCharsFast(c.bytes.data(), c.bytes.size());
    const char* base = c.bytes.data();
    const char* cur = base;
    const char* limit = base + c.bytes.size();
    while (cur < limit) {
        const char* nl = static_cast<const char*>(
            std::memchr(cur, '\n', static_cast<size_t>(limit - cur)));
        if (!nl) break;
        c.nl.push_back(static_cast<uint32_t>(nl - base));
        cur = nl + 1;
    }
    out.push_back(std::move(c));
    return chars;
}

} // namespace

std::string BufferSnapshot::Text() const {
    std::string out;
    out.reserve(size);
    for (const auto& chunk : chunks) {
        if (chunk) out.append(chunk->bytes);
    }
    return out;
}

bool BufferSnapshot::WriteTo(std::ostream& out) const {
    for (const auto& chunk : chunks) {
        if (!chunk || chunk->bytes.empty()) continue;
        out.write(chunk->bytes.data(), static_cast<std::streamsize>(chunk->bytes.size()));
        if (!out) return false;
    }
    return static_cast<bool>(out);
}

void TextBuffer::Assign(std::string text) { AssignRange(text.data(), text.size()); }

void TextBuffer::AssignRange(const char* data, size_t len) {
    chunks_.clear();
    size_ = len;
    std::vector<Chunk> built;
    built.reserve((len + kChunkBytes - 1) / kChunkBytes);
    size_t chars = 0;
    uint32_t offsets[kChunkBytes];   // newline offsets of the current chunk
    for (size_t p = 0; p < len; p += kChunkBytes) {
        const size_t n = std::min(kChunkBytes, len - p);
        Chunk c;
        c.bytes.assign(data + p, n);
        chars += CountCharsFast(c.bytes.data(), n);
        const char* base = c.bytes.data();
        const char* cur = base;
        const char* limit = base + n;
        size_t count = 0;
        while (cur < limit) {
            const char* nl = static_cast<const char*>(
                std::memchr(cur, '\n', static_cast<size_t>(limit - cur)));
            if (!nl) break;
            offsets[count++] = static_cast<uint32_t>(nl - base);
            cur = nl + 1;
        }
        if (count) c.nl.assign(offsets, offsets + count);
        built.push_back(std::move(c));
    }
    charCount_ = chars;
    chunks_.reserve(built.size());
    for (auto& c : built) chunks_.push_back(std::make_shared<Chunk>(std::move(c)));
    lineHint_ = 0;
    chunkHint_ = 0;
    Reindex();
}

void TextBuffer::Clear() { Assign({}); }

void TextBuffer::Reindex() {
    starts_.resize(chunks_.size());
    nlBefore_.resize(chunks_.size());
    uint64_t start = 0;
    size_t nl = 0;
    for (size_t i = 0; i < chunks_.size(); ++i) {
        starts_[i] = start;
        nlBefore_[i] = nl;
        start += chunks_[i]->bytes.size();
        nl += chunks_[i]->nl.size();
    }
    size_ = static_cast<size_t>(start);
    lineCount_ = nl + 1;
}

std::shared_ptr<const BufferSnapshot> TextBuffer::Snapshot() const {
    auto snap = std::make_shared<BufferSnapshot>();
    snap->chunks = chunks_;
    snap->starts = starts_;
    snap->nlBefore = nlBefore_;
    snap->size = size_;
    snap->charCount = charCount_;
    snap->lineCount = lineCount_;
    return snap;
}

void TextBuffer::Restore(const std::shared_ptr<const BufferSnapshot>& snapshot) {
    if (!snapshot) {
        Clear();
        return;
    }
    // Chunks are immutable by construction, so sharing the snapshot's chunks is
    // safe even though the live buffer holds a mutable handle to them.
    chunks_.clear();
    chunks_.reserve(snapshot->chunks.size());
    for (const auto& chunk : snapshot->chunks) {
        chunks_.push_back(std::const_pointer_cast<Chunk>(chunk));
    }
    starts_ = snapshot->starts;
    nlBefore_ = snapshot->nlBefore;
    size_ = snapshot->size;
    charCount_ = snapshot->charCount;
    lineCount_ = snapshot->lineCount;
}

bool TextBuffer::WriteTo(std::ostream& out) const {
    for (const auto& chunk : chunks_) {
        if (!chunk || chunk->bytes.empty()) continue;
        out.write(chunk->bytes.data(), static_cast<std::streamsize>(chunk->bytes.size()));
        if (!out) return false;
    }
    return static_cast<bool>(out);
}

size_t TextBuffer::ChunkOf(size_t off) const {
    if (starts_.empty()) return 0;
    const size_t hint = chunkHint_;
    if (hint < chunks_.size() && starts_[hint] <= off &&
        (hint + 1 >= chunks_.size() || starts_[hint + 1] > off)) {
        return hint;
    }
    auto it = std::upper_bound(starts_.begin(), starts_.end(), static_cast<uint64_t>(off));
    if (it == starts_.begin()) return 0;
    const size_t ci = static_cast<size_t>(it - starts_.begin() - 1);
    chunkHint_ = ci;
    return ci;
}

char TextBuffer::At(size_t off) const {
    if (off >= size_ || chunks_.empty()) return '\0';
    const size_t ci = ChunkOf(off);
    const size_t rel = off - static_cast<size_t>(starts_[ci]);
    if (rel >= chunks_[ci]->bytes.size()) return '\0';
    return chunks_[ci]->bytes[rel];
}

size_t TextBuffer::AlignDown(size_t off) const {
    off = std::min(off, size_);
    while (off > 0 && off < size_ &&
           (static_cast<unsigned char>(At(off)) & 0xC0) == 0x80) {
        --off;
    }
    return off;
}

size_t TextBuffer::PrevCodePoint(size_t off) const {
    off = std::min(off, size_);
    if (off == 0) return 0;
    --off;
    while (off > 0 && (static_cast<unsigned char>(At(off)) & 0xC0) == 0x80) --off;
    return off;
}

size_t TextBuffer::NextCodePoint(size_t off) const {
    off = std::min(off, size_);
    if (off >= size_) return size_;
    ++off;
    while (off < size_ && (static_cast<unsigned char>(At(off)) & 0xC0) == 0x80) ++off;
    return off;
}

std::string TextBuffer::Slice(size_t off, size_t len) const {
    if (off >= size_ || len == 0 || chunks_.empty()) return {};
    len = std::min(len, size_ - off);
    std::string out;
    out.reserve(len);
    size_t ci = ChunkOf(off);
    while (len > 0 && ci < chunks_.size()) {
        const auto& bytes = chunks_[ci]->bytes;
        const size_t base = static_cast<size_t>(starts_[ci]);
        const size_t rel = off > base ? off - base : 0;
        if (rel >= bytes.size()) {
            ++ci;
            continue;
        }
        const size_t take = std::min(len, bytes.size() - rel);
        out.append(bytes, rel, take);
        off += take;
        len -= take;
        ++ci;
    }
    return out;
}

std::string TextBuffer::Line(size_t line) const {
    std::string scratch;
    const std::string_view v = LineView(line, scratch);
    return std::string(v);
}

std::string_view TextBuffer::LineView(size_t line, std::string& scratch) const {
    const size_t a = LineStart(line);
    const size_t b = LineEnd(line);
    return RangeView(a, b, scratch);
}

std::string_view TextBuffer::RangeView(size_t begin, size_t end, std::string& scratch) const {
    if (end <= begin) return {};
    const size_t ci = ChunkOf(begin);
    if (ci < chunks_.size()) {
        const size_t base = static_cast<size_t>(starts_[ci]);
        const std::string& bytes = chunks_[ci]->bytes;
        if (base <= begin && end <= base + bytes.size()) {
            return std::string_view(bytes.data() + (begin - base), end - begin);
        }
    }
    scratch = Slice(begin, end - begin);
    return scratch;
}

size_t TextBuffer::LineStart(size_t line) const {
    if (chunks_.empty()) return 0;
    if (line == 0) return 0;
    // Find the chunk containing newline number (line-1).
    const size_t target = line - 1;
    size_t ci = 0;
    const size_t hint = lineHint_;
    if (hint < chunks_.size() && nlBefore_[hint] <= target &&
        (hint + 1 >= chunks_.size() || nlBefore_[hint + 1] > target)) {
        ci = hint;
    } else {
        auto it = std::upper_bound(nlBefore_.begin(), nlBefore_.end(), target,
            [](size_t value, size_t base) { return value < base; });
        if (it == nlBefore_.begin() || it > nlBefore_.end()) return size_;
        ci = static_cast<size_t>(it - nlBefore_.begin() - 1);
        lineHint_ = ci;
    }
    if (ci >= chunks_.size()) return size_;
    const size_t within = target - nlBefore_[ci];
    const auto& nl = chunks_[ci]->nl;
    if (within < nl.size()) {
        return static_cast<size_t>(starts_[ci]) + nl[within] + 1;
    }
    // The newline is not inside this chunk: the next chunk starts the line.
    return static_cast<size_t>(starts_[ci]) + chunks_[ci]->bytes.size();
}

size_t TextBuffer::LineEnd(size_t line) const {
    if (chunks_.empty()) return 0;
    if (line + 1 >= lineCount_) return size_;
    const size_t a = LineStart(line + 1);
    return a > 0 ? a - 1 : 0;
}

size_t TextBuffer::LineOf(size_t off) const {
    if (chunks_.empty()) return 0;
    off = std::min(off, size_);
    if (off == size_) return lineCount_ - 1;
    const size_t ci = ChunkOf(off);
    const size_t rel = off - static_cast<size_t>(starts_[ci]);
    const auto& nl = chunks_[ci]->nl;
    // The newline byte belongs to the line it terminates. lower_bound keeps
    // LineOf(LineEnd(line)) == line instead of jumping to the next line.
    const size_t within = NewlinesBefore(nl, rel);
    return static_cast<size_t>(nlBefore_[ci]) + within;
}

size_t TextBuffer::Find(size_t from, const std::string& needle) const {
    if (needle.empty() || chunks_.empty()) return std::string::npos;
    from = std::min(from, size_);
    if (from == size_) return std::string::npos;

    const auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
    std::string pattern;
    pattern.reserve(needle.size());
    for (unsigned char c : needle) pattern.push_back(lower(c));
    const size_t overlap = std::min(needle.size() - 1, kChunkBytes);

    std::string tail;
    size_t tailStart = 0;
    const size_t fromChunk = ChunkOf(from);
    for (size_t ci = fromChunk; ci < chunks_.size(); ++ci) {
        const std::string& bytes = chunks_[ci]->bytes;
        const size_t base = static_cast<size_t>(starts_[ci]);
        const size_t localFrom = (ci == fromChunk && base <= from) ? from - base : 0;
        std::string hay = tail;
        hay.append(bytes, localFrom, std::string::npos);
        const size_t hayStart = tail.empty() ? base + localFrom : tailStart;
        for (char& c : hay) c = lower(static_cast<unsigned char>(c));

        size_t searchFrom = 0;
        size_t pos;
        while ((pos = hay.find(pattern, searchFrom)) != std::string::npos) {
            const size_t absolute = hayStart + pos;
            if (absolute >= from) return absolute;
            searchFrom = pos + 1;
        }
        tail.clear();
        if (!hay.empty() && overlap > 0) {
            const size_t n = std::min(overlap, hay.size());
            tail = hay.substr(hay.size() - n);
            tailStart = hayStart + hay.size() - n;
        }
    }
    return std::string::npos;
}

void TextBuffer::AppendChunks(const std::string& text) {
    if (text.empty()) return;
    std::vector<Chunk> built;
    for (size_t p = 0; p < text.size(); p += kChunkBytes) {
        SplitInto(text, p, std::min(p + kChunkBytes, text.size()), built);
    }
    uint64_t start = size_;
    size_t nl = lineCount_ - 1;
    chunks_.reserve(chunks_.size() + built.size());
    starts_.reserve(starts_.size() + built.size());
    nlBefore_.reserve(nlBefore_.size() + built.size());
    for (auto& c : built) {
        starts_.push_back(start);
        nlBefore_.push_back(nl);
        start += c.bytes.size();
        nl += c.nl.size();
        chunks_.push_back(std::make_shared<Chunk>(std::move(c)));
    }
    size_ += text.size();
    charCount_ += CountCharsFast(text.data(), text.size());
    lineCount_ = static_cast<size_t>(nl) + 1;
}

size_t TextBuffer::Edit(size_t off, size_t removeLen, const std::string& insert) {
    off = std::min(off, size_);
    removeLen = std::min(removeLen, size_ - off);
    const size_t firstLine = LineOf(off);

    if (chunks_.empty()) {
        Assign(insert);
        return 0;
    }

    // Pure append at EOF: only the new chunks are built, nothing is re-indexed.
    if (removeLen == 0 && off == size_) {
        AppendChunks(insert);
        return firstLine;
    }

    const size_t end = off + removeLen;
    const size_t ci = ChunkOf(off);
    const size_t cj = removeLen == 0 ? ci : ChunkOf(end - 1);
    const size_t cStart = static_cast<size_t>(starts_[ci]);
    const size_t cjStart = static_cast<size_t>(starts_[cj]);
    const size_t headLen = off - cStart;
    const size_t tailAt = end > cjStart ? end - cjStart : 0;
    const std::string& ciBytes = chunks_[ci]->bytes;
    const std::string& cjBytes = chunks_[cj]->bytes;

    std::string replacement;
    replacement.reserve(headLen + insert.size() + cjBytes.size() - std::min(tailAt, cjBytes.size()));
    replacement.append(ciBytes, 0, std::min(headLen, ciBytes.size()));
    replacement.append(insert);
    if (tailAt < cjBytes.size()) replacement.append(cjBytes, tailAt, std::string::npos);

    // Characters and newlines that the replaced span contributed.
    size_t removedChars = 0;
    uint32_t removedNewlines = 0;
    for (size_t i = ci; i <= cj; ++i) {
        const auto& chunk = *chunks_[i];
        const size_t lo = i == ci ? headLen : 0;
        const size_t hi = i == cj ? tailAt : chunk.bytes.size();
        removedChars += CountCharsIn(chunk, lo, hi);
        removedNewlines += static_cast<uint32_t>(NewlinesBefore(chunk.nl, hi) -
                                                 NewlinesBefore(chunk.nl, lo));
    }

    std::vector<Chunk> middle;
    for (size_t p = 0; p < replacement.size(); p += kChunkBytes) {
        SplitInto(replacement, p, std::min(p + kChunkBytes, replacement.size()), middle);
    }

    const size_t tailCount = chunks_.size() - cj - 1;
    std::vector<std::shared_ptr<Chunk>> nextChunks;
    std::vector<uint64_t> nextStarts;
    std::vector<size_t> nextNl;
    nextChunks.reserve(ci + middle.size() + tailCount + 1);
    nextStarts.reserve(ci + middle.size() + tailCount + 1);
    nextNl.reserve(ci + middle.size() + tailCount + 1);

    // Prefix chunks are shared through shared_ptr, not deep copied.
    for (size_t i = 0; i < ci; ++i) {
        nextChunks.push_back(chunks_[i]);
        nextStarts.push_back(starts_[i]);
        nextNl.push_back(nlBefore_[i]);
    }
    uint64_t start = cStart;   // `replacement` starts at chunk ci's first byte
    size_t nl = nlBefore_[ci];
    for (auto& c : middle) {
        nextStarts.push_back(start);
        nextNl.push_back(nl);
        start += c.bytes.size();
        nl += c.nl.size();
        nextChunks.push_back(std::make_shared<Chunk>(std::move(c)));
    }
    // Suffix chunks keep their identity; only their absolute offsets shift.
    for (size_t i = cj + 1; i < chunks_.size(); ++i) {
        nextChunks.push_back(chunks_[i]);
        nextStarts.push_back(start);
        nextNl.push_back(nl);
        start += chunks_[i]->bytes.size();
        nl += chunks_[i]->nl.size();
    }

    // An empty replacement with no tail and no prefix leaves no chunk at all.
    if (nextChunks.empty()) {
        nextChunks.push_back(std::make_shared<Chunk>());
        nextStarts.push_back(0);
        nextNl.push_back(0);
    }

    chunks_ = std::move(nextChunks);
    starts_ = std::move(nextStarts);
    nlBefore_ = std::move(nextNl);
    size_ = static_cast<size_t>(start);
    charCount_ = charCount_ - removedChars + CountCharsFast(insert.data(), insert.size());
    lineCount_ = static_cast<size_t>(nl) + 1;
    return firstLine;
}

void TextBuffer::Append(const std::string& text) { Edit(size_, 0, text); }

} // namespace jrim
