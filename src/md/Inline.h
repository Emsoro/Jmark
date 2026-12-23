// SPDX-License-Identifier: MIT
// CommonMark / GFM inline parsing without a DOM or a text engine. Each emitted
// span carries the source byte range of every visible character, so the preview
// can paint it and hit-test the very same glyphs.
#pragma once

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace jrim {

struct InlineSpan {
    std::wstring text;
    // 1 bold, 2 italic, 4 strike, 8 code, 16 link, 32 highlight, 64 footnote ref
    unsigned flags = 0;
    // Per visible character: the source byte range it came from A rewritten
    // glyph (formula, image badge) points at the construct that replaced it.
    std::vector<size_t> src;
    std::vector<size_t> srcEnd;
    // Destination of a link span (kLink); empty for every other style. The
    // preview uses this to open the URL on Ctrl+click.
    std::string dest;
};

struct InlineRefs {
    // Link reference definitions, keyed by the normalised label: lowercase,
    // whitespace collapsed to single spaces. Value is the destination.
    std::unordered_map<std::string, std::string> links;
    // Footnote label -> printed ordinal.
    std::unordered_map<std::string, size_t> footnotes;
};

std::vector<InlineSpan> ParseInline(const std::string& text,
                                    const InlineRefs* refs = nullptr);

// Normalises a reference label the way CommonMark does: case-fold ASCII and
// collapse whitespace runs to one space, trimming the ends.
std::string NormaliseLabel(const std::string& label);

} // namespace jrim
