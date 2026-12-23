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

// Set on a span whose raw Markdown markup is being revealed while the caret
// sits inside it. The preview paints such spans in the mono "raw markup" style
// so the user can see and edit the backticks / asterisks / link syntax.
constexpr unsigned kInlineRevealed = 256;

struct InlineSpan {
    std::wstring text;
    // 1 bold, 2 italic, 4 strike, 8 code, 16 link, 32 highlight, 64 footnote ref,
    // 128 math, 256 revealed raw markup
    unsigned flags = 0;
    // Per visible character: the source byte range it came from A rewritten
    // glyph (formula, image badge) points at the construct that replaced it.
    std::vector<size_t> src;
    std::vector<size_t> srcEnd;
    // Destination of a link span (kLink); empty for every other style. The
    // preview uses this to open the URL on Ctrl+click.
    std::string dest;
    // For a span produced by a markup construct (code span, emphasis, link,
    // inline math, ...): the full source byte range of that construct including
    // its delimiters, relative to the input passed to ParseInline. npos when the
    // span is plain prose. The preview uses this to decide which construct to
    // reveal (and to draw the inline-code pill / background) while editing.
    size_t rawBegin = static_cast<size_t>(-1);
    size_t rawEnd = 0;
};

struct InlineRefs {
    // Link reference definitions, keyed by the normalised label: lowercase,
    // whitespace collapsed to single spaces. Value is the destination.
    std::unordered_map<std::string, std::string> links;
    // Footnote label -> printed ordinal.
    std::unordered_map<std::string, size_t> footnotes;
};

// `revealAt` is a byte offset in `text` (typically the preview caret minus the
// line's start). When it falls inside a markup construct's raw range, that
// construct is emitted as a single revealed span showing its raw Markdown
// source (with kInlineRevealed) instead of the rendered text. Pass npos to
// always render the styled form.
std::vector<InlineSpan> ParseInline(const std::string& text,
                                    const InlineRefs* refs = nullptr,
                                    size_t revealAt = static_cast<size_t>(-1));

// Normalises a reference label the way CommonMark does: case-fold ASCII and
// collapse whitespace runs to one space, trimming the ends.
std::string NormaliseLabel(const std::string& label);

} // namespace jrim
