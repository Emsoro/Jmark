// SPDX-License-Identifier: MIT
#include "Buffer.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace jrim {
namespace {

size_t CountChars(const std::string& text) {
    size_t n = 0;
    for (unsigned char c : text) {
        if ((c & 0xC0) != 0x80) ++n;
    }
    return n;
}

void SplitInto(const std::string& text, size_t begin, size_t end,
               std::vector<Chunk>& out, uint32_t nlBase) {
    Chunk c;
    c.nlBefore = nlBase;
    c.bytes.assign(text, begin, end - begin);
    for (size_t i = 0; i < c.bytes.size(); ++i) {
        if (c.bytes[i] == '\n') c.nl.push_back(static_cast<uint32_t>(i));
    }
    out.push_back(std::move(c));
}

} // namespace

void TextBuffer::Assign(std::string text) {
    chunks_.clear();
    starts_.clear();
    size_ = text.size();
    charCount_ = CountChars(text);
    if (!text.empty()) {
        for (size_t p = 0; p < text.size(); p += kChunkBytes) {
            SplitInto(text, p, std::min(p + kChunkBytes, text.size()), chunks_, 0);
        }
    }
    Reindex();
}

void TextBuffer::Clear() { Assign({}); }

void TextBuffer::Reindex() {
    starts_.resize(chunks_.size());
    uint64_t start = 0;
    uint32_t nl = 0;
    for (size_t i = 0; i < chunks_.size(); ++i) {
        starts_[i] = start;
        chunks_[i].nlBefore = nl;
        start += chunks_[i].bytes.size();
        nl += static_cast<uint32_t>(chunks_[i].nl.size());
    }
    lineCount_ = static_cast<size_t>(nl) + 1;
}

size_t TextBuffer::ChunkOf(size_t off) const {
    if (starts_.empty()) return 0;
    auto it = std::upper_bound(starts_.begin(), starts_.end(), static_cast<uint64_t>(off));
    if (it == starts_.begin()) return 0;
    return static_cast<size_t>(it - starts_.begin() - 1);
}

char TextBuffer::At(size_t off) const {
    if (off >= size_ || chunks_.empty()) return '\0';
    const size_t ci = ChunkOf(off);
    const size_t rel = off - static_cast<size_t>(starts_[ci]);
    return rel < chunks_[ci].bytes.size() ? chunks_[ci].bytes[rel] : '\n';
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
        const size_t base = static_cast<size_t>(starts_[ci]);
        const size_t rel = off > base ? off - base : 0;
        const size_t take = std::min(len, chunks_[ci].bytes.size() - rel);
        if (take > 0) out.append(chunks_[ci].bytes, rel, take);
        off += take;
        len -= take;
        ++ci;
    }
    return out;
}

std::string TextBuffer::Line(size_t line) const {
    const size_t a = LineStart(line);
    const size_t b = LineEnd(line);
    return b > a ? Slice(a, b - a) : std::string{};
}

size_t TextBuffer::LineStart(size_t line) const {
    if (chunks_.empty()) return 0;
    if (line == 0) return 0;
    // Find the chunk containing newline number (line-1).
    const uint32_t target = static_cast<uint32_t>(line - 1);
    auto it = std::upper_bound(chunks_.begin(), chunks_.end(), target,
        [](uint32_t value, const Chunk& c) { return value < c.nlBefore + c.nl.size(); });
    if (it == chunks_.end()) return size_;
    const size_t ci = static_cast<size_t>(it - chunks_.begin());
    const uint32_t within = target - chunks_[ci].nlBefore;
    if (within < chunks_[ci].nl.size()) {
        return static_cast<size_t>(starts_[ci]) + chunks_[ci].nl[within] + 1;
    }
    return static_cast<size_t>(starts_[ci]) + chunks_[ci].bytes.size();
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
    const auto& nl = chunks_[ci].nl;
    // The newline byte belongs to the line it terminates. lower_bound keeps
    // LineOf(LineEnd(line)) == line instead of jumping to the next line.
    const size_t within = static_cast<size_t>(
        std::lower_bound(nl.begin(), nl.end(), static_cast<uint32_t>(rel)) - nl.begin());
    return static_cast<size_t>(chunks_[ci].nlBefore) + within;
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
    for (size_t ci = ChunkOf(from); ci < chunks_.size(); ++ci) {
        const std::string& bytes = chunks_[ci].bytes;
        const size_t base = static_cast<size_t>(starts_[ci]);
        const size_t localFrom = (ci == ChunkOf(from) && base <= from) ? from - base : 0;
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

size_t TextBuffer::Edit(size_t off, size_t removeLen, const std::string& insert) {
    off = std::min(off, size_);
    removeLen = std::min(removeLen, size_ - off);
    const size_t firstLine = LineOf(off);

    if (chunks_.empty()) {
        Assign(insert);
        return 0;
    }

    const size_t removedChars = CountChars(Slice(off, removeLen));
    const size_t ci = ChunkOf(off);
    const size_t end = off + removeLen;
    const size_t cj = removeLen == 0 ? ci : ChunkOf(end == size_ ? size_ - 1 : end);

    std::string replacement;
    const size_t cStart = static_cast<size_t>(starts_[ci]);
    replacement.append(chunks_[ci].bytes, 0, off > cStart ? off - cStart : 0);
    replacement.append(insert);
    const size_t cjStart = static_cast<size_t>(starts_[cj]);
    const size_t tailAt = end > cjStart ? end - cjStart : 0;
    if (tailAt < chunks_[cj].bytes.size()) {
        replacement.append(chunks_[cj].bytes, tailAt, chunks_[cj].bytes.size() - tailAt);
    }

    std::vector<Chunk> rebuilt;
    rebuilt.reserve(ci + 1 + (replacement.size() + kChunkBytes - 1) / kChunkBytes +
                    (chunks_.size() - cj - 1));
    for (size_t i = 0; i < ci; ++i) rebuilt.push_back(chunks_[i]);
    for (size_t p = 0; p < replacement.size(); p += kChunkBytes) {
        SplitInto(replacement, p, std::min(p + kChunkBytes, replacement.size()), rebuilt, 0);
    }
    for (size_t i = cj + 1; i < chunks_.size(); ++i) rebuilt.push_back(chunks_[i]);

    // An empty replacement with no tail and no prefix leaves no chunk at all.
    if (rebuilt.empty()) rebuilt.emplace_back();
    chunks_ = std::move(rebuilt);
    size_ = size_ - removeLen + insert.size();
    charCount_ = charCount_ - removedChars + CountChars(insert);
    Reindex();
    return firstLine;
}

void TextBuffer::Append(const std::string& text) { Edit(size_, 0, text); }

} // namespace jrim
