// SPDX-License-Identifier: MIT
#include "Inline.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_map>

#include "Core.h"
#include "HtmlEntities.h"

namespace jrim {
namespace {

// ---------------------------------------------------------------------------
// UTF-8 helpers
// ---------------------------------------------------------------------------

bool DecodeUtf8(const std::string& s, size_t& i, wchar_t& out) {
    if (i >= s.size()) return false;
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { out = static_cast<wchar_t>(c); ++i; return true; }
    if (c < 0xE0 && i + 1 < s.size()) {
        out = static_cast<wchar_t>(((c & 0x1F) << 6) |
              (static_cast<unsigned char>(s[i + 1]) & 0x3F));
        i += 2; return true;
    }
    if (c < 0xF0 && i + 2 < s.size()) {
        out = static_cast<wchar_t>(((c & 0x0F) << 12) |
              ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
              (static_cast<unsigned char>(s[i + 2]) & 0x3F));
        i += 3; return true;
    }
    if (i + 3 < s.size()) {
        const unsigned long cp = ((static_cast<unsigned long>(c & 0x07)) << 18) |
            ((static_cast<unsigned long>(static_cast<unsigned char>(s[i + 1]) & 0x3F)) << 12) |
            ((static_cast<unsigned long>(static_cast<unsigned char>(s[i + 2]) & 0x3F)) << 6) |
            (static_cast<unsigned long>(static_cast<unsigned char>(s[i + 3]) & 0x3F));
        out = cp > 0xFFFF ? static_cast<wchar_t>(0xFFFD) : static_cast<wchar_t>(cp);
        i += 4; return true;
    }
    out = L'?'; ++i; return true;
}

bool PrevCodePoint(const std::string& s, size_t at, wchar_t& out) {
    if (at == 0) return false;
    size_t i = at - 1;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    return DecodeUtf8(s, i, out) && i <= at;
}

bool IsSpace(wchar_t c) {
    if (c == L' ' || c == L'\t' || c == L'\n' || c == L'\r') return true;
    if (c == 0x00A0 || c == 0x1680) return true;
    return (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 ||
           c == 0x202F || c == 0x205F || c == 0x3000;
}

bool IsPunct(wchar_t c) {
    if (c < 0x80) return std::ispunct(static_cast<unsigned char>(c)) != 0;
    if (c >= 0x2000 && c <= 0x206F) return true;      // general punctuation
    if (c >= 0x3000 && c <= 0x303F) return true;      // CJK symbols
    if (c >= 0xFF01 && c <= 0xFF0F) return true;      // fullwidth punctuation
    if (c >= 0xFF1A && c <= 0xFF20) return true;
    if (c >= 0xFF3B && c <= 0xFF40) return true;
    if (c >= 0xFF5B && c <= 0xFF65) return true;
    return false;
}

bool IsEscapable(unsigned char c) {
    return c < 0x80 && std::ispunct(c) != 0;
}

// ---------------------------------------------------------------------------
// Entities (the common named subset plus all numeric references)
// ---------------------------------------------------------------------------

// CommonMark follows the HTML5 named-reference table, including the legacy
// spellings that are valid without a trailing semicolon (&copy, &nbsp, ...).
// The table is generated into HtmlEntities.h from Python's html.entities.
bool DecodeEntity(const std::string& s, size_t at, std::wstring& out, size_t& end) {
    if (at >= s.size() || s[at] != '&') return false;
    const auto& table = html_entities::Table();

    if (at + 1 < s.size() && s[at + 1] == '#') {
        const size_t semi = s.find(';', at + 2);
        if (semi == std::string::npos || semi > at + 12) return false;
        int base = 10;
        size_t from = at + 2;
        if (from < semi && (s[from] == 'x' || s[from] == 'X')) {
            base = 16; ++from;
        }
        if (from >= semi) return false;
        unsigned long value = 0;
        for (size_t i = from; i < semi; ++i) {
            const char c = s[i];
            int digit = -1;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (base == 16 && c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else if (base == 16 && c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            if (digit < 0 || digit >= base) return false;
            value = value * static_cast<unsigned long>(base) + static_cast<unsigned long>(digit);
            if (value > 0x10FFFF) return false;
        }
        if (value == 0 || (value >= 0xD800 && value <= 0xDFFF)) {
            out.assign(1, 0xFFFD);
        } else if (value <= 0xFFFF) {
            out.assign(1, static_cast<wchar_t>(value));
        } else {
            const unsigned long cp = value - 0x10000;
            out.assign(2, 0);
            out[0] = static_cast<wchar_t>(0xD800 + (cp >> 10));
            out[1] = static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
        }
        end = semi + 1;
        return true;
    }

    // Prefer the longest match. A trailing ';' is part of the lookup key when
    // present; legacy names are stored both with and without it.
    const size_t limit = std::min<size_t>(32, s.size() - at - 1);
    for (size_t len = limit; len > 0; --len) {
        const auto found = table.find(s.substr(at + 1, len));
        if (found == table.end()) continue;
        out = found->second;
        end = at + 1 + len;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Delimiters and text pieces
// ---------------------------------------------------------------------------

constexpr unsigned kBold = 1;
constexpr unsigned kItalic = 2;
constexpr unsigned kStrike = 4;
constexpr unsigned kCode = 8;
constexpr unsigned kLink = 16;
constexpr unsigned kHighlight = 32;
// Inline formula ($...$): `text` carries the raw LaTeX so the painter can
// typeset it with MicroTeX instead of showing a Unicode approximation.
constexpr unsigned kMath = 128;

struct Piece {
    std::wstring text;
    unsigned flags = 0;
    std::vector<size_t> src;
    std::vector<size_t> srcEnd;
    std::string dest;   // link destination for kLink pieces
    size_t rawBegin = static_cast<size_t>(-1);
    size_t rawEnd = 0;
    // Delimiter metadata. `mark` is '*', '_', '~' or '='; count is the number
    // of unmatched characters left in this run.
    bool delim = false;
    char mark = 0;
    int count = 0;
    bool canOpen = false;
    bool canClose = false;
};

void AppendChar(Piece& p, wchar_t ch, size_t from, size_t to) {
    p.text.push_back(ch);
    p.src.push_back(from);
    p.srcEnd.push_back(to);
}

Piece Literal(std::wstring text, unsigned flags = 0) {
    Piece p;
    p.text = std::move(text);
    p.flags = flags;
    return p;
}

Piece Synthesised(std::wstring text, unsigned flags, size_t at, size_t until) {
    Piece p;
    p.flags = flags;
    p.src.assign(text.size(), at);
    p.srcEnd.assign(text.size(), until);
    p.text = std::move(text);
    return p;
}

Piece FromRange(const std::string& s, size_t begin, size_t end, unsigned flags) {
    Piece p;
    p.flags = flags;
    size_t i = begin;
    wchar_t ch = 0;
    while (i < end) {
        const size_t before = i;
        if (!DecodeUtf8(s, i, ch) || i > end) break;
        AppendChar(p, ch, before, i);
    }
    return p;
}

bool MatchAhead(const std::string& s, size_t at, const char* token) {
    const size_t n = std::strlen(token);
    return at + n <= s.size() && s.compare(at, n, token) == 0;
}

// Finds the ']' matching a '[' at `open`, honouring nested brackets.
size_t CloseBracket(const std::string& s, size_t open) {
    int depth = 0;
    for (size_t i = open; i < s.size(); ++i) {
        if (s[i] == '\\') { ++i; continue; }
        if (s[i] == '[') ++depth;
        else if (s[i] == ']') {
            if (--depth == 0) return i;
        }
    }
    return std::string::npos;
}

// Parses `(destination "title")`. Leaves `end` just past the ')'.
bool ParseLinkTarget(const std::string& s, size_t open, size_t& end, std::string* dest) {
    if (open >= s.size() || s[open] != '(') return false;
    size_t i = open + 1;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) ++i;
    std::string url;
    if (i < s.size() && s[i] == '<') {
        const size_t close = s.find('>', i + 1);
        if (close == std::string::npos) return false;
        url = s.substr(i + 1, close - i - 1);
        i = close + 1;
    } else {
        size_t start = i;
        int parens = 0;
        while (i < s.size()) {
            const char c = s[i];
            if (c == '\\' && i + 1 < s.size()) { i += 2; continue; }
            if (c == '(') ++parens;
            if (c == ')') {
                if (parens == 0) break;
                --parens;
            }
            if (c == ' ' || c == '\t' || c == '\n') break;
            ++i;
        }
        url = s.substr(start, i - start);
    }
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) ++i;
    if (i < s.size() && s[i] != ')') {
        // Optional title in ", ' or ( ).
        const char quote = s[i] == '"' ? '"' : (s[i] == '\'' ? '\'' : s[i] == '(' ? ')' : 0);
        if (quote == 0) return false;
        const size_t close = s.find(quote, i + 1);
        if (close == std::string::npos) return false;
        i = close + 1;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) ++i;
    }
    if (i >= s.size() || s[i] != ')') return false;
    if (dest) *dest = url;
    end = i + 1;
    return true;
}

bool AutolinkAt(const std::string& s, size_t at, size_t& end) {
    if (s[at] != '<') return false;
    const size_t close = s.find('>', at + 1);
    if (close == std::string::npos || close == at + 1) return false;
    const std::string body = s.substr(at + 1, close - at - 1);
    if (body.find_first_of(" \t\n<>") != std::string::npos) return false;
    const size_t colon = body.find(':');
    if (colon != std::string::npos) {
        if (colon < 2 || colon > 32) return false;
        for (size_t i = 0; i < colon; ++i) {
            const char c = body[i];
            const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if (!alpha && !(i > 0 && (std::isdigit(static_cast<unsigned char>(c)) ||
                                      c == '+' || c == '-' || c == '.'))) return false;
        }
    } else {
        bool hasAt = false;
        for (char c : body) {
            if (c == '@') { if (hasAt) return false; hasAt = true; }
        }
        if (!hasAt) return false;
    }
    end = close + 1;
    return true;
}

// GFM linkify literals: www., http(s):// and email addresses in plain text.
size_t LinkedLiteralEnd(const std::string& s, size_t at) {
    const auto boundary = [&](size_t i) {
        if (i == 0) return true;
        const unsigned char c = static_cast<unsigned char>(s[i - 1]);
        return !std::isalnum(c) && c != '.' && c != '@';
    };
    if (!boundary(at)) return std::string::npos;
    const bool url = MatchAhead(s, at, "http://") || MatchAhead(s, at, "https://") ||
                     MatchAhead(s, at, "ftp://") || MatchAhead(s, at, "www.");
    if (url) {
        size_t i = at;
        while (i < s.size()) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (IsSpace(c) || c == '<' || c == '>') break;
            ++i;
        }
        while (i > at && std::strchr(".,;:!?)]}'\"", s[i - 1]) != nullptr) --i;
        // A trailing underscore/hyphen is punctuation too, but only one of it.
        if (i > at && (s[i - 1] == '_' || s[i - 1] == '-')) --i;
        return i > at ? i : std::string::npos;
    }
    // Email autolink. Only a well-formed ASCII address counts: a local part of
    // [A-Za-z0-9._%+-] and a dotted domain ending in an alphabetic TLD of at
    // least two letters. Anything looser turned prose like "TFT/OLED@60fps输出"
    // into a mailto link (and the greedy scan swallowed the following CJK).
    const size_t atSign = s.find('@', at);
    if (atSign == std::string::npos || atSign == at || atSign - at > 64) {
        return std::string::npos;
    }
    for (size_t i = at; i < atSign; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (!std::isalnum(c) && c != '.' && c != '_' && c != '%' && c != '+' &&
            c != '-') {
            return std::string::npos;
        }
    }
    const size_t domainStart = atSign + 1;
    size_t j = domainStart;
    int labels = 0;
    while (j < s.size()) {
        const size_t labelStart = j;
        while (j < s.size() &&
               (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '-')) {
            ++j;
        }
        if (j == labelStart) break;
        ++labels;
        // A dot only continues the domain when another label follows it.
        if (j + 1 < s.size() && s[j] == '.' &&
            (std::isalnum(static_cast<unsigned char>(s[j + 1])) || s[j + 1] == '-')) {
            ++j;
            continue;
        }
        break;
    }
    if (labels < 2) return std::string::npos;
    const size_t lastDot = s.rfind('.', j - 1);
    if (lastDot == std::string::npos || lastDot < domainStart) return std::string::npos;
    const size_t tldLen = j - (lastDot + 1);
    if (tldLen < 2) return std::string::npos;
    for (size_t k = lastDot + 1; k < j; ++k) {
        if (!std::isalpha(static_cast<unsigned char>(s[k]))) return std::string::npos;
    }
    return j;
}

// ---------------------------------------------------------------------------
// Emphasis: CommonMark left/right flanking plus the "rule of three".
// ---------------------------------------------------------------------------

struct Flank {
    bool left = false;
    bool right = false;
    bool beforePunct = false;
    bool afterPunct = false;
};

Flank Flanking(const std::string& s, size_t begin, size_t end, char mark) {
    wchar_t before = 0, after = 0;
    const bool hasBefore = PrevCodePoint(s, begin, before);
    size_t probe = end;
    const bool hasAfter = DecodeUtf8(s, probe, after);
    Flank f;
    if (hasAfter && !IsSpace(after)) {
        f.left = !IsPunct(after) ||
                 (IsPunct(after) && (!hasBefore || IsSpace(before) || IsPunct(before)));
    }
    if (hasBefore && !IsSpace(before)) {
        f.right = !IsPunct(before) ||
                  (IsPunct(before) && (!hasAfter || IsSpace(after) || IsPunct(after)));
    }
    f.beforePunct = hasBefore && IsPunct(before);
    f.afterPunct = hasAfter && IsPunct(after);
    if (mark == '_') {
        // Underscores must not open inside a word: both tests use the original
        // left/right flanking values, not each other's result.
        const bool left = f.left, right = f.right;
        f.left = left && (!right || f.beforePunct);
        f.right = right && (!left || f.afterPunct);
    }
    return f;
}

unsigned FlagFor(char mark, int use) {
    if (mark == '*') return use >= 2 ? kBold : kItalic;
    if (mark == '_') return use >= 2 ? kBold : kItalic;
    if (mark == '~') return kStrike;
    if (mark == '=') return kHighlight;
    return 0;
}

void ConsumeDelimiter(Piece& p, int use, bool fromFront) {
    if (use <= 0 || p.text.empty()) return;
    const size_t n = std::min(static_cast<size_t>(use), p.text.size());
    if (fromFront) {
        p.text.erase(0, n);
        p.src.erase(p.src.begin(), p.src.begin() + static_cast<std::ptrdiff_t>(n));
        p.srcEnd.erase(p.srcEnd.begin(), p.srcEnd.begin() + static_cast<std::ptrdiff_t>(n));
    } else {
        p.text.erase(p.text.size() - n);
        p.src.resize(p.src.size() - n);
        p.srcEnd.resize(p.srcEnd.size() - n);
    }
    if (p.text.empty()) p.delim = false;
}

void ResolveEmphasis(std::vector<Piece>& pieces) {
    // Cap the backwards delimiter search so a line packed with unmatched
    // markers cannot turn one inline parse into an O(n^2) stall. Real prose
    // matches its nearest opener almost immediately and never reaches this.
    size_t budget = 4096 + pieces.size() * 16;
    for (size_t closer = 0; closer < pieces.size(); ++closer) {
        Piece& c = pieces[closer];
        if (!c.delim || !c.canClose || c.count <= 0) continue;
        bool matched = false;
        // A run of three (or four) delimiters can close twice: after consuming
        // one pair, restart the opener search from the beginning.
        while (c.count > 0) {
            bool found = false;
            for (size_t o = closer; o-- > 0;) {
            if (budget == 0) return; // unmatched markers stay literal
            --budget;
            Piece& opener = pieces[o];
            if (!opener.delim || !opener.canOpen || opener.count <= 0 ||
                opener.mark != c.mark) {
                continue;
            }
            // Rule of three: if one side can both open and close, a combined
            // run of 3 delimiters cannot be split into a matched pair.
            if ((opener.canClose || c.canOpen) &&
                ((opener.count + c.count) % 3 == 0) &&
                !((opener.count % 3 == 0) && (c.count % 3 == 0))) {
                continue;
            }
            int use = 1;
            if (c.mark == '~' || c.mark == '=') {
                use = std::min(opener.count, c.count);
                // A highlight is exactly '=='; strikethrough is exactly '~~'.
                // Single tildes stay literal: engineering prose uses them as
                // ranges ("2.5~15m/FOV 7~75"), which must not strike through
                // the text between two unrelated tildes (Typora / VSCode / GFM
                // previews all require the doubled marker).
                if (use >= 2) use = 2;
            } else if (opener.count >= 2 && c.count >= 2) {
                use = 2;
            }
            const unsigned flag = FlagFor(c.mark, use);
            // Record the full construct source range (opening delimiter through
            // closing delimiter) on the wrapped pieces so the preview can reveal
            // the raw markup when the caret sits inside it. An inner construct's
            // range is kept when one is already present.
            const size_t openStart = opener.src.front();
            const size_t closeEnd = c.srcEnd.back();
            for (size_t i = o + 1; i < closer; ++i) {
                pieces[i].flags |= flag;
                if (pieces[i].rawBegin == static_cast<size_t>(-1)) {
                    pieces[i].rawBegin = openStart;
                    pieces[i].rawEnd = closeEnd;
                }
            }
            opener.count -= use;
            c.count -= use;
            ConsumeDelimiter(opener, use, false); // opener loses its rightmost marks
            ConsumeDelimiter(c, use, true);       // closer loses its leftmost marks
            // Unmatched delimiters between a matched pair are literal text in
            // CommonMark's delimiter stack and are removed from further checks.
            for (size_t i = o + 1; i < closer; ++i) {
                if (pieces[i].delim && pieces[i].mark == c.mark) pieces[i].delim = false;
            }
                matched = true;
                found = true;
                break;
            }
            if (!found) break;
        }
        (void)matched;
    }
}

char AsciiLower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool EqualsFold(const std::string& s, size_t at, const char* word) {
    size_t i = 0;
    while (word[i] && at + i < s.size()) {
        if (AsciiLower(s[at + i]) != AsciiLower(word[i])) return false;
        ++i;
    }
    return word[i] == 0;
}

// Recognises the HTML tags VSCode's preview renders (and therefore hides as
// markup). Returns the byte after '>' and, for <img>, the decoded alt text.
bool HtmlTagAt(const std::string& s, size_t at, size_t& end, std::wstring& alt) {
    if (at >= s.size() || s[at] != '<') return false;
    if (s.compare(at, 4, "<!--") == 0) {
        const size_t close = s.find("-->", at + 4);
        if (close == std::string::npos) return false;
        end = close + 3;
        return true;
    }
    if (s.compare(at, 9, "<![CDATA[") == 0) {
        const size_t close = s.find("]]>", at + 9);
        if (close == std::string::npos) return false;
        end = close + 3;
        return true;
    }
    if (at + 1 < s.size() && (s[at + 1] == '?' || s[at + 1] == '!')) {
        const size_t close = s.find('>', at + 2);
        if (close == std::string::npos) return false;
        end = close + 1;
        return true;
    }

    size_t p = at + 1;
    const bool closing = p < s.size() && s[p] == '/';
    if (closing) ++p;
    if (p >= s.size() || !std::isalpha(static_cast<unsigned char>(s[p]))) return false;
    const size_t nameBegin = p;
    while (p < s.size() && (std::isalnum(static_cast<unsigned char>(s[p])) ||
                            s[p] == '-' || s[p] == ':')) ++p;
    const size_t nameEnd = p;
    char quote = 0;
    while (p < s.size()) {
        const char c = s[p];
        if (quote) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            end = p + 1;
            break;
        }
        ++p;
    }
    if (p >= s.size()) return false;

    if (closing || !EqualsFold(s, nameBegin, "img")) return true;
    // Pull out alt="..." so the preview can still show an image badge.
    size_t q = nameEnd;
    while (q < end) {
        while (q < end && std::isspace(static_cast<unsigned char>(s[q]))) ++q;
        const size_t attrBegin = q;
        while (q < end && (std::isalnum(static_cast<unsigned char>(s[q])) ||
                           s[q] == '-' || s[q] == ':')) ++q;
        const bool isAlt = q > attrBegin && EqualsFold(s, attrBegin, "alt");
        while (q < end && std::isspace(static_cast<unsigned char>(s[q]))) ++q;
        if (q >= end || s[q] != '=') {
            if (q == attrBegin) ++q;
            continue;
        }
        ++q;
        while (q < end && std::isspace(static_cast<unsigned char>(s[q]))) ++q;
        char attrQuote = q < end && (s[q] == '"' || s[q] == '\'') ? s[q] : 0;
        if (attrQuote) ++q;
        const size_t valueBegin = q;
        while (q < end) {
            if (attrQuote && s[q] == attrQuote) break;
            if (!attrQuote && std::isspace(static_cast<unsigned char>(s[q]))) break;
            ++q;
        }
        if (isAlt) {
            size_t k = valueBegin;
            while (k < q) {
                std::wstring decoded;
                size_t decodedEnd = 0;
                if (DecodeEntity(s, k, decoded, decodedEnd)) {
                    alt += decoded;
                    k = decodedEnd;
                } else {
                    wchar_t ch = 0;
                    const size_t before = k;
                    if (!DecodeUtf8(s, k, ch) || k > q) { k = before + 1; continue; }
                    alt.push_back(ch);
                }
            }
        }
        if (attrQuote && q < end) ++q;
    }
    return true;
}

constexpr int kMaxInlineDepth = 32;

} // namespace

std::string NormaliseLabel(const std::string& label) {
    std::string out;
    bool pendingSpace = false;
    for (char c : label) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            pendingSpace = !out.empty();
        } else {
            if (pendingSpace) out.push_back(' ');
            pendingSpace = false;
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    return out;
}

std::vector<InlineSpan> ParseInlineImpl(const std::string& input, const InlineRefs* refs,
                                        size_t revealAt, int depth);

std::vector<InlineSpan> ParseInline(const std::string& input, const InlineRefs* refs,
                                    size_t revealAt) {
    return ParseInlineImpl(input, refs, revealAt, 0);
}

std::vector<InlineSpan> ParseInlineImpl(const std::string& input, const InlineRefs* refs,
                                        size_t revealAt, int depth) {
    // A backslash at the end of a line is a hard line break, not literal text.
    // The line has already been split from the buffer, so consume it here.
    std::string adjusted = input;
    size_t trailing = adjusted.size();
    while (trailing > 0 && adjusted[trailing - 1] == '\\') --trailing;
    if ((adjusted.size() - trailing) % 2 == 1) adjusted.pop_back();
    const std::string& s = adjusted;

    std::vector<Piece> pieces;
    Piece plain;
    auto flush = [&]() {
        if (!plain.text.empty()) pieces.push_back(std::move(plain));
        plain = Piece{};
    };

    size_t i = 0;
    while (i < s.size()) {
        const unsigned char uc = static_cast<unsigned char>(s[i]);

        // Backslash escapes take precedence over every construct.
        if (s[i] == '\\' && i + 1 < s.size() &&
            IsEscapable(static_cast<unsigned char>(s[i + 1]))) {
            flush();
            pieces.push_back(FromRange(s, i + 1, i + 2, 0));
            i += 2;
            continue;
        }
        // Code spans: the closing run must be exactly as long as the opening.
        if (s[i] == '`') {
            size_t runEnd = i;
            while (runEnd < s.size() && s[runEnd] == '`') ++runEnd;
            const size_t ticks = runEnd - i;
            size_t close = runEnd;
            bool found = false;
            while (close < s.size()) {
                const size_t next = s.find('`', close);
                if (next == std::string::npos) break;
                size_t after = next;
                while (after < s.size() && s[after] == '`') ++after;
                if (after - next == ticks) {
                    size_t from = runEnd, to = next;
                    // One leading and one trailing space are stripped when both
                    // are present and the span is not entirely spaces.
                    bool allSpaces = true;
                    for (size_t k = from; k < to; ++k) {
                        if (s[k] != ' ' && s[k] != '\n' && s[k] != '\t') allSpaces = false;
                    }
                    if (!allSpaces && to > from && s[from] == ' ' && s[to - 1] == ' ') {
                        ++from; --to;
                    }
                    Piece code;
                    code.flags = kCode;
                    code.rawBegin = i;
                    code.rawEnd = after;
                    size_t k = from;
                    wchar_t ch = 0;
                    while (k < to) {
                        const size_t before = k;
                        DecodeUtf8(s, k, ch);
                        AppendChar(code, ch == L'\n' || ch == L'\r' ? L' ' : ch, before, k);
                    }
                    flush();
                    if (!code.text.empty()) pieces.push_back(std::move(code));
                    close = after;
                    found = true;
                    break;
                }
                close = after;
            }
            if (found) { i = close; continue; }
            flush();
            pieces.push_back(FromRange(s, i, runEnd, 0));
            i = runEnd;
            continue;
        }
        // Footnote references.
        if (MatchAhead(s, i, "[^") && refs) {
            const size_t close = s.find(']', i + 2);
            if (close != std::string::npos && close > i + 2) {
                const auto found = refs->footnotes.find(s.substr(i + 2, close - i - 2));
                if (found != refs->footnotes.end()) {
                    flush();
                    pieces.push_back(Synthesised(
                        L"[" + std::to_wstring(found->second) + L"]", 64, i, close + 1));
                    i = close + 1;
                    continue;
                }
            }
        }
        // Images and links.
        if (s[i] == '!' && i + 1 < s.size() && s[i + 1] == '[') {
            const size_t close = CloseBracket(s, i + 1);
            if (close != std::string::npos) {
                size_t targetEnd = 0;
                std::string dest;
                if (ParseLinkTarget(s, close + 1, targetEnd, &dest)) {
                    flush();
                    std::wstring alt;
                    if (depth < kMaxInlineDepth) {
                        for (const auto& part : ParseInlineImpl(
                                 s.substr(i + 2, close - i - 2), refs,
                                 static_cast<size_t>(-1), depth + 1)) {
                            alt += part.text;
                        }
                    } else {
                        alt = wui::Utf8ToWide(s.substr(i + 2, close - i - 2));
                    }
                    Piece badge = Synthesised(L"[图] " + alt, kLink, i, targetEnd);
                    badge.rawBegin = i;
                    badge.rawEnd = targetEnd;
                    badge.dest = dest;
                    pieces.push_back(std::move(badge));
                    i = targetEnd;
                    continue;
                }
            }
        }
        if (s[i] == '[') {
            const size_t close = CloseBracket(s, i);
            if (close != std::string::npos) {
                size_t targetEnd = 0;
                std::string dest;
                bool inlineLink = ParseLinkTarget(s, close + 1, targetEnd, &dest);
                std::string label;
                if (!inlineLink && close + 1 < s.size() && s[close + 1] == '[') {
                    const size_t refEnd = s.find(']', close + 2);
                    if (refEnd != std::string::npos) {
                        label = s.substr(close + 2, refEnd - close - 2);
                        targetEnd = refEnd + 1;
                    }
                } else if (!inlineLink) {
                    label = s.substr(i + 1, close - i - 1);
                    targetEnd = close + 1;
                }
                if (label.empty()) label = s.substr(i + 1, close - i - 1);
                const std::string normalised = NormaliseLabel(label);
                bool resolved = inlineLink;
                if (!resolved && refs != nullptr) {
                    const auto found = refs->links.find(normalised);
                    if (found != refs->links.end()) {
                        resolved = true;
                        dest = found->second;
                    }
                }
                if (resolved && depth < kMaxInlineDepth) {
                    flush();
                    auto inner = ParseInlineImpl(s.substr(i + 1, close - i - 1), refs,
                                                 static_cast<size_t>(-1), depth + 1);
                    for (auto& part : inner) {
                        // The recursive parse saw a substring; shift its source
                        // ranges back onto the original document.
                        for (size_t& v : part.src) v += i + 1;
                        for (size_t& v : part.srcEnd) v += i + 1;
                        if (part.rawBegin != static_cast<size_t>(-1)) {
                            part.rawBegin += i + 1;
                            part.rawEnd += i + 1;
                        }
                        // Links cannot nest; keep the inner text but drop a
                        // nested link flag so the painter emits one underline.
                        part.flags |= kLink;
                        if (part.dest.empty()) part.dest = dest;
                        Piece linked;
                        linked.text = std::move(part.text);
                        linked.flags = part.flags;
                        linked.src = std::move(part.src);
                        linked.srcEnd = std::move(part.srcEnd);
                        linked.dest = std::move(part.dest);
                        // The whole link `[text](url)` is one construct: while
                        // the caret is anywhere in it, reveal its raw markup.
                        // An inner construct's tighter range (e.g. a code span
                        // inside the link text) wins over the link's range.
                        if (part.rawBegin == static_cast<size_t>(-1)) {
                            linked.rawBegin = i;
                            linked.rawEnd = targetEnd;
                        } else {
                            linked.rawBegin = part.rawBegin;
                            linked.rawEnd = part.rawEnd;
                        }
                        pieces.push_back(std::move(linked));
                    }
                    i = targetEnd;
                    continue;
                }
            }
        }
        // Angle autolinks.
        if (s[i] == '<') {
            size_t end = 0;
            if (AutolinkAt(s, i, end)) {
                flush();
                Piece link = FromRange(s, i + 1, end - 1, kLink);
                link.rawBegin = i;
                link.rawEnd = end;
                link.dest = s.substr(i + 1, end - i - 2);
                if (link.text.find(L"mailto:") == 0) {
                    link.text.erase(0, 7);
                    link.src.erase(link.src.begin(), link.src.begin() + 7);
                    link.srcEnd.erase(link.srcEnd.begin(), link.srcEnd.begin() + 7);
                } else if (link.dest.find(':') == std::string::npos) {
                    // An email autolink (<name@host>) has no scheme of its own.
                    link.dest = "mailto:" + link.dest;
                }
                if (!link.text.empty()) pieces.push_back(std::move(link));
                i = end;
                continue;
            }
            size_t tagEnd = 0;
            std::wstring alt;
            if (HtmlTagAt(s, i, tagEnd, alt)) {
                flush();
                size_t nameAt = i + 1;
                if (nameAt < s.size() && s[nameAt] == '/') ++nameAt;
                const bool isBr = EqualsFold(s, nameAt, "br") &&
                    (nameAt + 2 >= s.size() ||
                     !std::isalnum(static_cast<unsigned char>(s[nameAt + 2])));
                if (isBr) {
                    pieces.push_back(Synthesised(L"\n", 0, i, tagEnd));
                } else if (!alt.empty()) {
                    Piece badge = Synthesised(L"[图] " + alt, kLink, i, tagEnd);
                    badge.rawBegin = i;
                    badge.rawEnd = tagEnd;
                    pieces.push_back(std::move(badge));
                }
                i = tagEnd;
                continue;
            }
        }
        // HTML entities.
        if (s[i] == '&') {
            std::wstring decoded;
            size_t end = 0;
            if (DecodeEntity(s, i, decoded, end)) {
                flush();
                Piece entity;
                for (wchar_t ch : decoded) AppendChar(entity, ch, i, end);
                pieces.push_back(std::move(entity));
                i = end;
                continue;
            }
        }
        // Inline math.
        if (s[i] == '$') {
            size_t end = i + 1;
            while (end < s.size() && s[end] != '$') {
                if (s[end] == '\\' && end + 1 < s.size()) ++end;
                ++end;
            }
            if (end < s.size() && end > i + 1) {
                flush();
                Piece math = Synthesised(
                    wui::Utf8ToWide(s.substr(i + 1, end - i - 1)),
                    kMath, i, end + 1);
                math.rawBegin = i;
                math.rawEnd = end + 1;
                pieces.push_back(std::move(math));
                i = end + 1;
                continue;
            }
        }
        // Emphasis / strikethrough / highlight delimiters.
        if (uc == '*' || uc == '_' || uc == '~' || uc == '=') {
            size_t runEnd = i;
            while (runEnd < s.size() &&
                   static_cast<unsigned char>(s[runEnd]) == uc) ++runEnd;
            const int count = static_cast<int>(runEnd - i);
            const bool usable = uc == '*' || uc == '_' ||
                                (uc == '~' && count == 2) ||
                                (uc == '=' && count == 2);
            if (usable) {
                const Flank f = Flanking(s, i, runEnd, static_cast<char>(uc));
                Piece d = FromRange(s, i, runEnd, 0);
                d.delim = true;
                d.mark = static_cast<char>(uc);
                d.count = count;
                d.canOpen = f.left;
                d.canClose = f.right;
                flush();
                pieces.push_back(std::move(d));
                i = runEnd;
                continue;
            }
        }
        // GFM link literals (linkify).
        if ((uc == 'h' || uc == 'w' || std::isalnum(uc)) ) {
            const size_t end = LinkedLiteralEnd(s, i);
            if (end != std::string::npos) {
                flush();
                Piece literal = FromRange(s, i, end, kLink);
                literal.dest = s.substr(i, end - i);
                if (literal.dest.rfind("www.", 0) == 0) {
                    literal.dest = "http://" + literal.dest;
                } else if (literal.dest.find(':') == std::string::npos) {
                    literal.dest = "mailto:" + literal.dest;
                }
                pieces.push_back(std::move(literal));
                i = end;
                continue;
            }
        }
        wchar_t ch = 0;
        const size_t before = i;
        if (!DecodeUtf8(s, i, ch)) break;
        AppendChar(plain, ch, before, i);
    }
    flush();
    ResolveEmphasis(pieces);

    // Compaction: merge adjacent runs with the same style and drop the markers
    // that were consumed by emphasis. Clicking an empty span would otherwise
    // map to a byte range that no longer exists in the buffer.
    std::vector<InlineSpan> out;
    for (Piece& p : pieces) {
        if (p.text.empty()) continue;
        // Formulas and code spans are never merged with a neighbour: two
        // adjacent `$a$$b$` runs would concatenate their LaTeX into one wrong
        // formula, and code spans carry their own raw markup range. Spans with
        // distinct raw ranges also stay separate so a reveal can target exactly
        // one construct.
        if (!out.empty() && out.back().flags == p.flags && out.back().dest == p.dest &&
            out.back().rawBegin == p.rawBegin && out.back().rawEnd == p.rawEnd &&
            (p.flags & kMath) == 0 && (p.flags & kCode) == 0 &&
            p.rawBegin == static_cast<size_t>(-1)) {
            InlineSpan& back = out.back();
            back.text += p.text;
            back.src.insert(back.src.end(), p.src.begin(), p.src.end());
            back.srcEnd.insert(back.srcEnd.end(), p.srcEnd.begin(), p.srcEnd.end());
        } else {
            InlineSpan span;
            span.text = p.text;
            span.flags = p.flags;
            span.src = p.src;
            span.srcEnd = p.srcEnd;
            span.dest = p.dest;
            span.rawBegin = p.rawBegin;
            span.rawEnd = p.rawEnd;
            out.push_back(std::move(span));
        }
    }

    // Reveal: when the caret lands inside a markup construct, replace the whole
    // construct's rendered spans with a single span showing its raw Markdown
    // source (delimiters included) so the user can see and edit the syntax.
    // Pick the innermost construct containing `revealAt` (smallest raw range).
    if (revealAt != static_cast<size_t>(-1)) {
        size_t rb = static_cast<size_t>(-1), re = 0;
        size_t best = static_cast<size_t>(-1);
        for (const auto& sp : out) {
            if (sp.rawBegin == static_cast<size_t>(-1)) continue;
            if (sp.rawBegin <= revealAt && revealAt < sp.rawEnd) {
                const size_t len = sp.rawEnd - sp.rawBegin;
                if (len < best) { best = len; rb = sp.rawBegin; re = sp.rawEnd; }
            }
        }
        if (rb != static_cast<size_t>(-1)) {
            // Carry the covered spans' style bits and link destination onto the
            // revealed span: a revealed link stays a link (accent + underline +
            // Ctrl+click), while code / emphasis keep their own styling.
            unsigned style = 0;
            std::string dest;
            for (const auto& sp : out) {
                if (sp.src.empty() || sp.src.front() < rb || sp.srcEnd.back() > re) continue;
                style |= sp.flags;
                if (dest.empty()) dest = sp.dest;
            }
            std::vector<InlineSpan> expanded;
            bool inserted = false;
            for (const auto& sp : out) {
                // A span belongs to the revealed construct if its source bytes
                // lie inside [rb, re) (the delimiters themselves have no span).
                const bool inside = !sp.src.empty() &&
                    sp.src.front() >= rb && sp.srcEnd.back() <= re;
                if (inside) {
                    if (!inserted) {
                        InlineSpan raw;
                        raw.flags = kInlineRevealed | (style & ~kInlineRevealed);
                        raw.dest = dest;
                        raw.rawBegin = rb;
                        raw.rawEnd = re;
                        size_t k = rb;
                        wchar_t ch = 0;
                        while (k < re) {
                            const size_t before = k;
                            if (!DecodeUtf8(s, k, ch) || k > re) break;
                            raw.text.push_back(ch == L'\n' || ch == L'\r' ? L' ' : ch);
                            raw.src.push_back(before);
                            raw.srcEnd.push_back(k);
                        }
                        expanded.push_back(std::move(raw));
                        inserted = true;
                    }
                    continue;
                }
                expanded.push_back(sp);
            }
            out = std::move(expanded);
        }
    }
    return out;
}

} // namespace jrim
