// SPDX-License-Identifier: MIT
#include "MathRender.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <unordered_map>
#include <vector>

#include "MicroTexWin32.h"

namespace jrim {
namespace {

// Greek letters, operators, relations, arrows and common symbols. Keeping the
// table generous matters more than completeness: unknown commands fall back to
// their bare name so the formula stays readable instead of showing backslashes.
const std::unordered_map<std::wstring, std::wstring>& Symbols() {
    static const std::unordered_map<std::wstring, std::wstring> table = {
        // Lower-case Greek
        {L"alpha", L"α"}, {L"beta", L"β"}, {L"gamma", L"γ"}, {L"delta", L"δ"},
        {L"epsilon", L"ε"}, {L"varepsilon", L"ϵ"}, {L"zeta", L"ζ"}, {L"eta", L"η"},
        {L"theta", L"θ"}, {L"vartheta", L"ϑ"}, {L"iota", L"ι"}, {L"kappa", L"κ"},
        {L"lambda", L"λ"}, {L"mu", L"μ"}, {L"nu", L"ν"}, {L"xi", L"ξ"},
        {L"pi", L"π"}, {L"varpi", L"ϖ"}, {L"rho", L"ρ"}, {L"varrho", L"ϱ"},
        {L"sigma", L"σ"}, {L"varsigma", L"ς"}, {L"tau", L"τ"}, {L"upsilon", L"υ"},
        {L"phi", L"φ"}, {L"varphi", L"ϕ"}, {L"chi", L"χ"}, {L"psi", L"ψ"},
        {L"omega", L"ω"},
        // Upper-case Greek
        {L"Gamma", L"Γ"}, {L"Delta", L"Δ"}, {L"Theta", L"Θ"}, {L"Lambda", L"Λ"},
        {L"Xi", L"Ξ"}, {L"Pi", L"Π"}, {L"Sigma", L"Σ"}, {L"Phi", L"Φ"},
        {L"Psi", L"Ψ"}, {L"Omega", L"Ω"},
        // Arithmetic
        {L"times", L"×"}, {L"cdot", L"·"}, {L"cdotp", L"·"}, {L"pm", L"±"},
        {L"mp", L"∓"}, {L"div", L"÷"}, {L"ast", L"∗"}, {L"star", L"⋆"},
        {L"circ", L"∘"}, {L"bullet", L"∙"}, {L"oplus", L"⊕"}, {L"ominus", L"⊖"},
        {L"otimes", L"⊗"}, {L"oslash", L"⊘"}, {L"odot", L"⊙"}, {L"dagger", L"†"},
        {L"ddagger", L"‡"}, {L"amalg", L"⨿"}, {L"bigcirc", L"◯"},
        // Relations
        {L"leq", L"≤"}, {L"le", L"≤"}, {L"leqslant", L"⩽"}, {L"geq", L"≥"},
        {L"ge", L"≥"}, {L"geqslant", L"⩾"}, {L"neq", L"≠"}, {L"ne", L"≠"},
        {L"approx", L"≈"}, {L"equiv", L"≡"}, {L"sim", L"∼"}, {L"simeq", L"≃"},
        {L"cong", L"≅"}, {L"asymp", L"≍"}, {L"doteq", L"≐"}, {L"propto", L"∝"},
        {L"ll", L"≪"}, {L"gg", L"≫"}, {L"prec", L"≺"}, {L"succ", L"≻"},
        {L"preceq", L"⪯"}, {L"succeq", L"⪰"}, {L"subset", L"⊂"},
        {L"supset", L"⊃"}, {L"subseteq", L"⊆"}, {L"supseteq", L"⊇"},
        {L"subsetneq", L"⊊"}, {L"supsetneq", L"⊋"}, {L"sqsubseteq", L"⊑"},
        {L"sqsupseteq", L"⊒"}, {L"in", L"∈"}, {L"notin", L"∉"}, {L"ni", L"∋"},
        {L"owns", L"∋"}, {L"mid", L"∣"}, {L"nmid", L"∤"}, {L"parallel", L"∥"},
        {L"nparallel", L"∦"}, {L"perp", L"⊥"}, {L"vdash", L"⊢"}, {L"dashv", L"⊣"},
        {L"models", L"⊨"}, {L"vDash", L"⊨"}, {L"top", L"⊤"}, {L"bot", L"⊥"},
        {L"triangleq", L"≜"}, {L"angle", L"∠"}, {L"measuredangle", L"∡"},
        // Set / logic
        {L"cup", L"∪"}, {L"cap", L"∩"}, {L"bigcup", L"⋃"}, {L"bigcap", L"⋂"},
        {L"bigvee", L"⋁"}, {L"bigwedge", L"⋀"}, {L"bigoplus", L"⨁"},
        {L"bigotimes", L"⨂"}, {L"bigodot", L"⨀"}, {L"setminus", L"∖"},
        {L"smallsetminus", L"∖"}, {L"emptyset", L"∅"}, {L"varnothing", L"∅"},
        {L"complement", L"∁"}, {L"forall", L"∀"}, {L"exists", L"∃"},
        {L"nexists", L"∄"}, {L"neg", L"¬"}, {L"lnot", L"¬"}, {L"land", L"∧"},
        {L"wedge", L"∧"}, {L"lor", L"∨"}, {L"vee", L"∨"}, {L"therefore", L"∴"},
        {L"because", L"∵"},
        // Arrows
        {L"rightarrow", L"→"}, {L"to", L"→"}, {L"gets", L"←"},
        {L"leftarrow", L"←"}, {L"leftrightarrow", L"↔"}, {L"Rightarrow", L"⇒"},
        {L"Leftarrow", L"⇐"}, {L"Leftrightarrow", L"⇔"}, {L"longrightarrow", L"⟶"},
        {L"longleftarrow", L"⟵"}, {L"longleftrightarrow", L"⟷"},
        {L"Longrightarrow", L"⟹"}, {L"Longleftarrow", L"⟸"},
        {L"Longleftrightarrow", L"⟺"}, {L"implies", L"⟹"}, {L"impliedby", L"⟸"},
        {L"iff", L"⟺"}, {L"mapsto", L"↦"}, {L"longmapsto", L"⟼"},
        {L"uparrow", L"↑"}, {L"downarrow", L"↓"}, {L"updownarrow", L"↕"},
        {L"Updownarrow", L"⇕"}, {L"nearrow", L"↗"}, {L"searrow", L"↘"},
        {L"swarrow", L"↙"}, {L"nwarrow", L"↖"}, {L"hookrightarrow", L"↪"},
        {L"hookleftarrow", L"↩"}, {L"rightharpoonup", L"⇀"},
        {L"rightharpoondown", L"⇁"}, {L"rightleftharpoons", L"⇌"},
        {L"leadsto", L"⇝"},
        // Big operators
        {L"sum", L"∑"}, {L"prod", L"∏"}, {L"coprod", L"∐"}, {L"int", L"∫"},
        {L"iint", L"∬"}, {L"iiint", L"∭"}, {L"oint", L"∮"},
        // Misc
        {L"infty", L"∞"}, {L"partial", L"∂"}, {L"nabla", L"∇"}, {L"hbar", L"ℏ"},
        {L"ell", L"ℓ"}, {L"Re", L"ℜ"}, {L"Im", L"ℑ"}, {L"aleph", L"ℵ"},
        {L"beth", L"ℶ"}, {L"gimel", L"ℷ"}, {L"wp", L"℘"}, {L"mho", L"℧"},
        {L"degree", L"°"}, {L"prime", L"′"}, {L"second", L"″"}, {L"third", L"‴"},
        {L"ldots", L"…"}, {L"dots", L"…"}, {L"dotsc", L"…"}, {L"cdots", L"⋯"},
        {L"dotsb", L"⋯"}, {L"dotsm", L"⋯"}, {L"dotsi", L"⋯"}, {L"vdots", L"⋮"},
        {L"ddots", L"⋱"},
        {L"triangle", L"△"}, {L"bigtriangleup", L"△"},
        {L"bigtriangledown", L"▽"}, {L"square", L"□"}, {L"blacksquare", L"■"},
        {L"diamond", L"⋄"}, {L"Diamond", L"◇"}, {L"checkmark", L"✓"},
        {L"clubsuit", L"♣"}, {L"diamondsuit", L"♢"}, {L"heartsuit", L"♡"},
        {L"spadesuit", L"♠"}, {L"flat", L"♭"}, {L"natural", L"♮"},
        {L"sharp", L"♯"}, {L"S", L"§"}, {L"P", L"¶"}, {L"pounds", L"£"},
        {L"yen", L"¥"}, {L"euro", L"€"},
        // Delimiters and punctuation
        {L"vert", L"|"}, {L"lvert", L"|"}, {L"rvert", L"|"}, {L"Vert", L"‖"},
        {L"lVert", L"‖"}, {L"rVert", L"‖"}, {L"langle", L"⟨"}, {L"rangle", L"⟩"},
        {L"lceil", L"⌈"}, {L"rceil", L"⌉"}, {L"lfloor", L"⌊"},
        {L"rfloor", L"⌋"}, {L"lbrace", L"{"}, {L"rbrace", L"}"},
        {L"lbrack", L"["}, {L"rbrack", L"]"}, {L"backslash", L"\\"},
        {L"colon", L":"},
    };
    return table;
}

const std::unordered_map<wchar_t, wchar_t>& Superscripts() {
    static const std::unordered_map<wchar_t, wchar_t> table = {
        {L'0', L'⁰'}, {L'1', L'¹'}, {L'2', L'²'}, {L'3', L'³'}, {L'4', L'⁴'},
        {L'5', L'⁵'}, {L'6', L'⁶'}, {L'7', L'⁷'}, {L'8', L'⁸'}, {L'9', L'⁹'},
        {L'+', L'⁺'}, {L'-', L'⁻'}, {L'=', L'⁼'}, {L'(', L'⁽'}, {L')', L'⁾'},
        {L'a', L'ᵃ'}, {L'b', L'ᵇ'}, {L'c', L'ᶜ'}, {L'd', L'ᵈ'}, {L'e', L'ᵉ'},
        {L'f', L'ᶠ'}, {L'g', L'ᵍ'}, {L'h', L'ʰ'}, {L'i', L'ⁱ'}, {L'j', L'ʲ'},
        {L'k', L'ᵏ'}, {L'l', L'ˡ'}, {L'm', L'ᵐ'}, {L'n', L'ⁿ'}, {L'o', L'ᵒ'},
        {L'p', L'ᵖ'}, {L'r', L'ʳ'}, {L's', L'ˢ'}, {L't', L'ᵗ'}, {L'u', L'ᵘ'},
        {L'v', L'ᵛ'}, {L'w', L'ʷ'}, {L'x', L'ˣ'}, {L'y', L'ʸ'}, {L'z', L'ᶻ'},
        {L'A', L'ᴬ'}, {L'B', L'ᴮ'}, {L'D', L'ᴰ'}, {L'E', L'ᴱ'}, {L'G', L'ᴳ'},
        {L'H', L'ᴴ'}, {L'I', L'ᴵ'}, {L'J', L'ᴶ'}, {L'K', L'ᴷ'}, {L'L', L'ᴸ'},
        {L'M', L'ᴹ'}, {L'N', L'ᴺ'}, {L'O', L'ᴼ'}, {L'P', L'ᴾ'}, {L'R', L'ᴿ'},
        {L'T', L'ᵀ'}, {L'U', L'ᵁ'}, {L'V', L'ⱽ'}, {L'W', L'ᵂ'},
        {L'α', L'ᵅ'}, {L'β', L'ᵝ'}, {L'γ', L'ᵞ'}, {L'δ', L'ᵟ'},
        {L'ε', L'ᵋ'}, {L'θ', L'ᶿ'}, {L'φ', L'ᵠ'}, {L'χ', L'ᵡ'},
    };
    return table;
}

const std::unordered_map<wchar_t, wchar_t>& Subscripts() {
    static const std::unordered_map<wchar_t, wchar_t> table = {
        {L'0', L'₀'}, {L'1', L'₁'}, {L'2', L'₂'}, {L'3', L'₃'}, {L'4', L'₄'},
        {L'5', L'₅'}, {L'6', L'₆'}, {L'7', L'₇'}, {L'8', L'₈'}, {L'9', L'₉'},
        {L'+', L'₊'}, {L'-', L'₋'}, {L'=', L'₌'}, {L'(', L'₍'}, {L')', L'₎'},
        {L'a', L'ₐ'}, {L'e', L'ₑ'}, {L'h', L'ₕ'}, {L'i', L'ᵢ'}, {L'j', L'ⱼ'},
        {L'k', L'ₖ'}, {L'l', L'ₗ'}, {L'm', L'ₘ'}, {L'n', L'ₙ'}, {L'o', L'ₒ'},
        {L'p', L'ₚ'}, {L'r', L'ᵣ'}, {L's', L'ₛ'}, {L't', L'ₜ'}, {L'u', L'ᵤ'},
        {L'v', L'ᵥ'}, {L'x', L'ₓ'},
        {L'β', L'ᵦ'}, {L'γ', L'ᵧ'}, {L'ρ', L'ᵨ'}, {L'φ', L'ᵩ'}, {L'χ', L'ᵪ'},
    };
    return table;
}

void SkipSpaces(const std::wstring& s, size_t& i) {
    while (i < s.size() && (s[i] == L' ' || s[i] == L'\t' || s[i] == L'\n' ||
                            s[i] == L'\r')) {
        ++i;
    }
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\n' || s[a] == L'\r')) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\n' ||
                     s[b - 1] == L'\r')) {
        --b;
    }
    return s.substr(a, b - a);
}

// Reads one LaTeX argument: a balanced {...} group, a single command (when the
// argument itself is a command such as \frac\alpha\beta), or one character.
std::wstring ReadGroup(const std::wstring& s, size_t& i) {
    SkipSpaces(s, i);
    if (i >= s.size()) return {};
    if (s[i] != L'{') {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            const size_t start = i++;
            if (::iswalpha(s[i])) {
                while (i < s.size() && ::iswalpha(s[i])) ++i;
            } else {
                ++i;
            }
            return s.substr(start, i - start);
        }
        return std::wstring(1, s[i++]);
    }
    int depth = 0;
    const size_t start = i + 1;
    for (; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            ++i; // \{ and \} are literal braces, not group boundaries
            continue;
        }
        if (s[i] == L'{') {
            ++depth;
        } else if (s[i] == L'}') {
            --depth;
            if (depth == 0) {
                const std::wstring out = s.substr(start, i - start);
                ++i;
                return out;
            }
        }
    }
    return s.substr(start);
}

std::wstring ReadOptionalBracket(const std::wstring& s, size_t& i) {
    SkipSpaces(s, i);
    if (i >= s.size() || s[i] != L'[') return {};
    int depth = 0;
    for (size_t end = i + 1; end < s.size(); ++end) {
        if (s[end] == L'[') {
            ++depth;
        } else if (s[end] == L']') {
            if (depth == 0) {
                const std::wstring out = s.substr(i + 1, end - i - 1);
                i = end + 1;
                return out;
            }
            --depth;
        }
    }
    return {};
}

bool IsCommandAt(const std::wstring& s, size_t i, const wchar_t* name) {
    if (i >= s.size() || s[i] != L'\\') return false;
    size_t j = i + 1;
    size_t k = 0;
    while (name[k] != L'\0') {
        if (j >= s.size() || s[j] != name[k]) return false;
        ++j;
        ++k;
    }
    return j >= s.size() || !::iswalpha(s[j]);
}

bool IsPlainToken(const std::wstring& s) {
    for (wchar_t ch : s) {
        if (ch == L' ' || ch == L'\t' || ch == L'\n' || ch == L'\r' || ch == L'+' ||
            ch == L'-' || ch == L'=' || ch == L'/' || ch == L',' || ch == L';' ||
            ch == L'<' || ch == L'>') {
            return false;
        }
    }
    return !s.empty();
}

// Ceiling on macro/group nesting in the Unicode fallback renderer. Beyond it
// the raw source is returned verbatim instead of recursing further; stack
// overflow is not catchable and must be prevented structurally.
constexpr int kMaxMathDepth = 48;
std::wstring ConvertImpl(const std::wstring& s, bool multiline, int depth);

std::wstring Parenthesise(const std::wstring& s) {
    return IsPlainToken(s) ? s : L"(" + s + L")";
}

std::wstring MapScript(const std::wstring& text, bool superscript) {
    const auto& table = superscript ? Superscripts() : Subscripts();
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t ch : text) {
        const auto it = table.find(ch);
        if (it == table.end()) return {};
        out.push_back(it->second);
    }
    return out;
}

// Converts a super/subscript argument. Fully mappable content uses Unicode
// script characters (x^2 -> x², a_i -> aᵢ, \sum_{i=1}^n -> ∑ᵢ₌₁ⁿ); anything
// else falls back to an explicit ^(...) / _(...) so nothing is silently
// dropped or misread (x^{ab} must not print as xab).
std::wstring Script(const std::wstring& display, bool superscript) {
    const std::wstring text = Trim(display);
    if (text.empty()) return {};
    if (superscript) {
        if (text == L"∘" || text == L"°") return L"°";
        if (text == L"′" || text == L"'") return L"′";
        if (text == L"″") return L"″";
        if (text == L"‴") return L"‴";
    }
    const std::wstring mapped = MapScript(text, superscript);
    if (!mapped.empty()) return mapped;
    const wchar_t marker = superscript ? L'^' : L'_';
    if (text.size() == 1 && text[0] != L' ') return std::wstring(1, marker) + text;
    return std::wstring(1, marker) + L"(" + text + L")";
}

std::wstring SupLabel(const std::wstring& display) {
    const std::wstring text = Trim(display);
    if (text.empty()) return {};
    const std::wstring mapped = MapScript(text, true);
    if (!mapped.empty()) return mapped;
    return L"(" + text + L")";
}

std::wstring Fraction(const std::wstring& numLatex, const std::wstring& denLatex,
                      int depth) {
    const std::wstring num = Trim(ConvertImpl(numLatex, false, depth + 1));
    const std::wstring den = Trim(ConvertImpl(denLatex, false, depth + 1));
    return Parenthesise(num) + L"/" + Parenthesise(den);
}

std::wstring ApplyAccent(const std::wstring& display, wchar_t mark, bool eachChar) {
    if (display.empty()) return display;
    std::wstring out;
    out.reserve(display.size() * 2);
    if (eachChar) {
        for (wchar_t ch : display) {
            out.push_back(ch);
            out.push_back(mark);
        }
    } else {
        out = display;
        out.push_back(mark);
    }
    return out;
}

std::wstring UnescapeText(const std::wstring& raw) {
    std::wstring out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == L'\\' && i + 1 < raw.size()) {
            const wchar_t next = raw[i + 1];
            if (next == L'%' || next == L'$' || next == L'&' || next == L'#' ||
                next == L'_' || next == L'{' || next == L'}' || next == L'\\') {
                out.push_back(next);
                ++i;
                continue;
            }
        }
        if (raw[i] == L'~') {
            out.push_back(L' ');
            continue;
        }
        out.push_back(raw[i]);
    }
    return out;
}

void AppendCodePoint(std::wstring& out, char32_t cp) {
    if (cp <= 0xFFFF) {
        out.push_back(static_cast<wchar_t>(cp));
    } else {
        cp -= 0x10000;
        out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
    }
}

std::wstring MapBlackboard(const std::wstring& display) {
    static const char32_t upper[26] = {
        0x1D538, 0x1D539, 0x2102, 0x1D53B, 0x1D53C, 0x1D53D, 0x1D53E, 0x210D,
        0x1D540, 0x1D541, 0x1D542, 0x1D543, 0x1D544, 0x2115, 0x1D546, 0x2119,
        0x211A, 0x211D, 0x1D54A, 0x1D54B, 0x1D54C, 0x1D54D, 0x1D54E, 0x1D54F,
        0x1D550, 0x2124,
    };
    std::wstring out;
    out.reserve(display.size() * 2);
    for (wchar_t ch : display) {
        if (ch >= L'A' && ch <= L'Z') {
            AppendCodePoint(out, upper[ch - L'A']);
        } else if (ch >= L'a' && ch <= L'z') {
            AppendCodePoint(out, 0x1D552 + (ch - L'a'));
        } else if (ch >= L'0' && ch <= L'9') {
            AppendCodePoint(out, 0x1D7D8 + (ch - L'0'));
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::wstring MapScriptAlphabet(const std::wstring& display) {
    static const char32_t upper[26] = {
        0x1D49C, 0x212C, 0x1D49E, 0x1D49F, 0x2130, 0x2131, 0x1D4A2, 0x210B,
        0x2110, 0x1D4A5, 0x1D4A6, 0x2112, 0x2133, 0x1D4A9, 0x1D4AA, 0x1D4AB,
        0x1D4AC, 0x211B, 0x1D4AE, 0x1D4AF, 0x1D4B0, 0x1D4B1, 0x1D4B2, 0x1D4B3,
        0x1D4B4, 0x1D4B5,
    };
    static const char32_t lower[26] = {
        0x1D4B6, 0x1D4B7, 0x1D4B8, 0x1D4B9, 0x212F, 0x1D4BB, 0x210A, 0x1D4BD,
        0x1D4BE, 0x1D4BF, 0x1D4C0, 0x1D4C1, 0x1D4C2, 0x1D4C3, 0x2134, 0x1D4C5,
        0x1D4C6, 0x1D4C7, 0x1D4C8, 0x1D4C9, 0x1D4CA, 0x1D4CB, 0x1D4CC, 0x1D4CD,
        0x1D4CE, 0x1D4CF,
    };
    std::wstring out;
    out.reserve(display.size() * 2);
    for (wchar_t ch : display) {
        if (ch >= L'A' && ch <= L'Z') {
            AppendCodePoint(out, upper[ch - L'A']);
        } else if (ch >= L'a' && ch <= L'z') {
            AppendCodePoint(out, lower[ch - L'a']);
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::wstring MapBold(const std::wstring& display) {
    std::wstring out;
    out.reserve(display.size() * 2);
    for (wchar_t ch : display) {
        if (ch >= L'A' && ch <= L'Z') {
            AppendCodePoint(out, 0x1D400 + (ch - L'A'));
        } else if (ch >= L'a' && ch <= L'z') {
            AppendCodePoint(out, 0x1D41A + (ch - L'a'));
        } else if (ch >= L'0' && ch <= L'9') {
            AppendCodePoint(out, 0x1D7CE + (ch - L'0'));
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

// Splits an environment body on top-level \\ row separators. Braces and nested
// \begin...\end environments shield their own row breaks.
std::vector<std::wstring> SplitRows(const std::wstring& body) {
    std::vector<std::wstring> rows;
    std::wstring cur;
    int braces = 0;
    int envs = 0;
    size_t i = 0;
    while (i < body.size()) {
        if (body[i] == L'\\') {
            if (i + 1 < body.size() && body[i + 1] == L'\\' && braces == 0 && envs == 0) {
                rows.push_back(cur);
                cur.clear();
                i += 2;
                size_t j = i;
                while (j < body.size() && body[j] == L' ') ++j;
                if (j < body.size() && body[j] == L'[') {
                    const size_t close = body.find(L']', j);
                    if (close != std::wstring::npos) i = close + 1;
                }
                continue;
            }
            if (IsCommandAt(body, i, L"begin")) {
                ++envs;
                cur.append(body, i, 6);
                i += 6;
                continue;
            }
            if (IsCommandAt(body, i, L"end")) {
                if (envs > 0) --envs;
                cur.append(body, i, 4);
                i += 4;
                continue;
            }
            cur.push_back(body[i]);
            if (i + 1 < body.size()) {
                cur.push_back(body[i + 1]);
                i += 2;
            } else {
                ++i;
            }
            continue;
        }
        if (body[i] == L'{') ++braces;
        if (body[i] == L'}' && braces > 0) --braces;
        cur.push_back(body[i]);
        ++i;
    }
    rows.push_back(cur);
    return rows;
}

std::vector<std::wstring> SplitCells(const std::wstring& row) {
    std::vector<std::wstring> cells;
    std::wstring cur;
    int braces = 0;
    int envs = 0;
    size_t i = 0;
    while (i < row.size()) {
        if (row[i] == L'\\') {
            if (IsCommandAt(row, i, L"begin")) {
                ++envs;
                cur.append(row, i, 6);
                i += 6;
                continue;
            }
            if (IsCommandAt(row, i, L"end")) {
                if (envs > 0) --envs;
                cur.append(row, i, 4);
                i += 4;
                continue;
            }
            cur.push_back(row[i]);
            if (i + 1 < row.size()) {
                cur.push_back(row[i + 1]);
                i += 2;
            } else {
                ++i;
            }
            continue;
        }
        if (row[i] == L'{') ++braces;
        if (row[i] == L'}' && braces > 0) --braces;
        if (row[i] == L'&' && braces == 0 && envs == 0) {
            cells.push_back(cur);
            cur.clear();
            ++i;
            continue;
        }
        cur.push_back(row[i]);
        ++i;
    }
    cells.push_back(cur);
    return cells;
}

std::wstring JoinLines(const std::vector<std::wstring>& lines, bool multiline) {
    std::wstring out;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) out += multiline ? L"\n" : L" ; ";
        out += lines[i];
    }
    return out;
}

std::wstring ConvertEnvironment(const std::wstring& envName, const std::wstring& body,
                                bool multiline, int depth) {
    std::wstring env = envName;
    if (!env.empty() && env.back() == L'*') env.pop_back();

    const bool matrixLike = env == L"matrix" || env == L"pmatrix" ||
        env == L"bmatrix" || env == L"Bmatrix" || env == L"vmatrix" ||
        env == L"Vmatrix" || env == L"smallmatrix" || env == L"array";
    const bool cases = env == L"cases" || env == L"dcases" || env == L"rcases";

    std::vector<std::wstring> rows = SplitRows(body);
    std::vector<std::wstring> lines;
    for (const std::wstring& row : rows) {
        if (Trim(row).empty()) continue;
        std::vector<std::wstring> cells = SplitCells(row);
        std::vector<std::wstring> rendered;
        for (const std::wstring& cell : cells) {
            rendered.push_back(Trim(ConvertImpl(cell, false, depth + 1)));
        }
        std::wstring line;
        if (matrixLike || cases) {
            for (size_t c = 0; c < rendered.size(); ++c) {
                if (c > 0) line += L"  ";
                line += rendered[c];
            }
            line = Trim(line);
        } else {
            // aligned/align: `a &= b` splits into "a" and "= b"; one space keeps
            // the relation readable whether or not the source had spaces.
            for (size_t c = 0; c < rendered.size(); ++c) {
                if (rendered[c].empty()) continue;
                if (!line.empty()) line += L' ';
                line += rendered[c];
            }
        }
        if (line.empty()) continue;
        if (env == L"pmatrix") line = L"( " + line + L" )";
        else if (env == L"bmatrix") line = L"[ " + line + L" ]";
        else if (env == L"Bmatrix") line = L"{ " + line + L" }";
        else if (env == L"vmatrix") line = L"| " + line + L" |";
        else if (env == L"Vmatrix") line = L"‖ " + line + L" ‖";
        lines.push_back(std::move(line));
    }
    if (lines.empty()) return {};
    if (cases) {
        if (lines.size() == 1) {
            lines[0] = L"{ " + lines[0];
        } else {
            for (size_t r = 0; r < lines.size(); ++r) {
                const wchar_t* piece = r == 0 ? L"⎧ " :
                    (r + 1 == lines.size() ? L"⎩ " : L"⎨ ");
                lines[r] = piece + lines[r];
            }
        }
    }
    return JoinLines(lines, multiline);
}

void HandleCommand(const std::wstring& name, const std::wstring& s, size_t& i,
                   std::wstring& out, bool multiline, int depth) {
    // --- fractions ---------------------------------------------------------
    if (name == L"frac" || name == L"dfrac" || name == L"tfrac" || name == L"cfrac") {
        const std::wstring a = ReadGroup(s, i);
        const std::wstring b = ReadGroup(s, i);
        out += Fraction(a, b, depth);
        return;
    }
    // --- roots -------------------------------------------------------------
    if (name == L"sqrt") {
        const std::wstring index = ReadOptionalBracket(s, i);
        const std::wstring radicand = ConvertImpl(ReadGroup(s, i), false, depth + 1);
        const std::wstring inner = radicand.size() > 1 ? L"(" + radicand + L")" : radicand;
        out += index.empty() ? L"" : SupLabel(ConvertImpl(index, false, depth + 1));
        out += L"√";
        out += inner;
        return;
    }
    // --- binomial ----------------------------------------------------------
    if (name == L"binom" || name == L"dbinom" || name == L"tbinom") {
        const std::wstring a = Trim(ConvertImpl(ReadGroup(s, i), false, depth + 1));
        const std::wstring b = Trim(ConvertImpl(ReadGroup(s, i), false, depth + 1));
        out += L"C(" + a + L"," + b + L")";
        return;
    }
    // --- text and font wrappers -------------------------------------------
    if (name == L"text" || name == L"textrm" || name == L"textbf" ||
        name == L"textit" || name == L"textsf" || name == L"texttt" ||
        name == L"mbox" || name == L"hbox") {
        out += UnescapeText(ReadGroup(s, i));
        return;
    }
    if (name == L"operatorname") {
        if (i < s.size() && s[i] == L'*') ++i;
        out += UnescapeText(ReadGroup(s, i));
        return;
    }
    if (name == L"mathbb") {
        out += MapBlackboard(ConvertImpl(ReadGroup(s, i), false, depth + 1));
        return;
    }
    if (name == L"mathcal" || name == L"mathscr") {
        out += MapScriptAlphabet(ConvertImpl(ReadGroup(s, i), false, depth + 1));
        return;
    }
    if (name == L"mathbf" || name == L"boldsymbol" || name == L"bm" ||
        name == L"pmb") {
        out += MapBold(ConvertImpl(ReadGroup(s, i), false, depth + 1));
        return;
    }
    if (name == L"mathrm" || name == L"mathit" || name == L"mathsf" ||
        name == L"mathtt" || name == L"mathfrak" || name == L"mathnormal") {
        out += ConvertImpl(ReadGroup(s, i), false, depth + 1);
        return;
    }
    // --- accents -----------------------------------------------------------
    const auto accent = [&](wchar_t mark, bool eachChar) {
        out += ApplyAccent(ConvertImpl(ReadGroup(s, i), false, depth + 1), mark, eachChar);
    };
    if (name == L"hat" || name == L"widehat") { accent(0x0302, false); return; }
    if (name == L"bar") { accent(0x0304, false); return; }
    if (name == L"overline") { accent(0x0305, true); return; }
    if (name == L"underline") { accent(0x0332, true); return; }
    if (name == L"tilde" || name == L"widetilde") { accent(0x0303, false); return; }
    if (name == L"vec" || name == L"overrightarrow") { accent(0x20D7, false); return; }
    if (name == L"dot") { accent(0x0307, false); return; }
    if (name == L"ddot") { accent(0x0308, false); return; }
    if (name == L"acute") { accent(0x0301, false); return; }
    if (name == L"grave") { accent(0x0300, false); return; }
    if (name == L"check") { accent(0x030C, false); return; }
    if (name == L"breve") { accent(0x0306, false); return; }
    if (name == L"mathring" || name == L"ring") { accent(0x030A, false); return; }
    if (name == L"overbrace" || name == L"underbrace") {
        out += ConvertImpl(ReadGroup(s, i), false, depth + 1);
        return;
    }
    if (name == L"overset" || name == L"stackrel" || name == L"underset") {
        const std::wstring top = Trim(ConvertImpl(ReadGroup(s, i), false, depth + 1));
        const std::wstring base = ConvertImpl(ReadGroup(s, i), false, depth + 1);
        out += base;
        out += Script(top, name != L"underset");
        return;
    }
    // --- environments ------------------------------------------------------
    if (name == L"begin") {
        const std::wstring envRaw = Trim(ReadGroup(s, i));
        std::wstring env = envRaw;
        if (!env.empty() && env.back() == L'*') env.pop_back();
        if (env == L"array" || env == L"alignedat" || env == L"alignat") {
            ReadGroup(s, i); // column spec / column count
        }
        // Find the matching \end{envRaw}, allowing nested environments.
        const size_t bodyStart = i;
        size_t pos = i;
        int depth = 1;
        size_t endStart = std::wstring::npos;
        size_t endAfter = std::wstring::npos;
        while (pos < s.size()) {
            const size_t b = s.find(L"\\begin{", pos);
            const size_t e = s.find(L"\\end{", pos);
            if (e == std::wstring::npos) break;
            if (b != std::wstring::npos && b < e) {
                ++depth;
                pos = b + 7;
                continue;
            }
            const size_t close = s.find(L'}', e + 5);
            if (close == std::wstring::npos) break;
            const std::wstring eName = Trim(s.substr(e + 5, close - (e + 5)));
            if (eName == envRaw) {
                --depth;
                if (depth == 0) {
                    endStart = e;
                    endAfter = close + 1;
                    break;
                }
            }
            pos = close + 1;
        }
        if (endStart == std::wstring::npos) {
            endStart = s.size();
            endAfter = s.size();
        }
        const std::wstring body = s.substr(bodyStart, endStart - bodyStart);
        i = endAfter;
        out += ConvertEnvironment(envRaw, body, multiline, depth);
        return;
    }
    if (name == L"end") {
        ReadGroup(s, i);
        return;
    }
    // --- delimiters --------------------------------------------------------
    if (name == L"left" || name == L"right" || name == L"middle") {
        size_t j = i;
        while (j < s.size() && (s[j] == L' ' || s[j] == L'\t')) ++j;
        if (j < s.size() && s[j] == L'.') i = j + 1; // invisible delimiter
        return;
    }
    if (name == L"big" || name == L"Big" || name == L"bigg" || name == L"Bigg" ||
        name == L"bigl" || name == L"bigr" || name == L"Bigl" || name == L"Bigr" ||
        name == L"biggl" || name == L"biggr" || name == L"Biggl" || name == L"Biggr" ||
        name == L"bigm" || name == L"Bigm") {
        return;
    }
    // --- spacing -----------------------------------------------------------
    if (name == L"quad") { out += L"\u2003"; return; }
    if (name == L"qquad") { out += L"\u2003\u2003"; return; }
    if (name == L"enspace") { out += L"\u2002"; return; }
    if (name == L"thinspace") { out += L"\u2009"; return; }
    if (name == L"hspace" || name == L"vspace" || name == L"kern" || name == L"mkern" ||
        name == L"mskip" || name == L"hskip" || name == L"phantom" ||
        name == L"hphantom" || name == L"vphantom" || name == L"color" ||
        name == L"label") {
        if ((name == L"hspace" || name == L"vspace") && i < s.size() && s[i] == L'*') {
            ++i;
        }
        ReadGroup(s, i);
        return;
    }
    if (name == L"textcolor") {
        ReadGroup(s, i); // colour name
        out += ConvertImpl(ReadGroup(s, i), false, depth + 1);
        return;
    }
    if (name == L"boxed") {
        out += L"[" + ConvertImpl(ReadGroup(s, i), false, depth + 1) + L"]";
        return;
    }
    if (name == L"tag") {
        if (i < s.size() && s[i] == L'*') ++i;
        out += L" (" + UnescapeText(ReadGroup(s, i)) + L")";
        return;
    }
    if (name == L"pmod" || name == L"pod") {
        const std::wstring arg = ConvertImpl(ReadGroup(s, i), false, depth + 1);
        out += name == L"pmod" ? L" (mod " + arg + L")" : L" (" + arg + L")";
        return;
    }
    if (name == L"mod" || name == L"bmod") {
        if (!out.empty() && out.back() != L' ') out += L' ';
        out += L"mod ";
        return;
    }
    if (name == L"substack") {
        const std::wstring body = ReadGroup(s, i);
        std::vector<std::wstring> lines;
        for (const std::wstring& row : SplitRows(body)) {
            const std::wstring line = Trim(ConvertImpl(row, false, depth + 1));
            if (!line.empty()) lines.push_back(line);
        }
        out += JoinLines(lines, false);
        return;
    }
    if (name == L"not") {
        SkipSpaces(s, i);
        if (i < s.size()) {
            if (s[i] == L'=') { out += L"≠"; ++i; return; }
            if (s[i] == L'<') { out += L"≮"; ++i; return; }
            if (s[i] == L'>') { out += L"≯"; ++i; return; }
            if (s[i] == L'\\' && i + 1 < s.size()) {
                size_t j = i + 1;
                while (j < s.size() && ::iswalpha(s[j])) ++j;
                const std::wstring negated = s.substr(i + 1, j - (i + 1));
                static const std::unordered_map<std::wstring, std::wstring> negTable = {
                    {L"in", L"∉"}, {L"ni", L"∌"}, {L"equiv", L"≢"},
                    {L"sim", L"≁"}, {L"approx", L"≉"}, {L"cong", L"≇"},
                    {L"subset", L"⊄"}, {L"supset", L"⊅"}, {L"subseteq", L"⊈"},
                    {L"supseteq", L"⊉"}, {L"parallel", L"∦"}, {L"mid", L"∤"},
                    {L"exists", L"∄"}, {L"leq", L"≰"}, {L"le", L"≰"},
                    {L"geq", L"≱"}, {L"ge", L"≱"},
                };
                const auto it = negTable.find(negated);
                if (it != negTable.end()) {
                    out += it->second;
                    i = j;
                    return;
                }
            }
        }
        out += L"¬";
        return;
    }
    if (name == L"newline") {
        out += multiline ? L"\n" : L" ; ";
        return;
    }
    // Style switches that carry no glyph of their own.
    if (name == L"displaystyle" || name == L"textstyle" || name == L"scriptstyle" ||
        name == L"scriptscriptstyle" || name == L"limits" || name == L"nolimits" ||
        name == L"mathstrut" || name == L"strut" || name == L"smash" ||
        name == L"nonumber" || name == L"notag" || name == L"hfill" ||
        name == L"vfill" || name == L"allowbreak" || name == L"relax") {
        return;
    }
    // --- symbol table ------------------------------------------------------
    const auto& table = Symbols();
    const auto it = table.find(name);
    if (it != table.end()) {
        out += it->second;
        return;
    }
    // Unknown command: keep the bare name (existing behaviour) so an
    // unsupported macro never prints its backslash.
    out += name;
}

std::wstring ConvertImpl(const std::wstring& s, bool multiline, int depth) {
    if (depth > kMaxMathDepth) return s;
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        const wchar_t c = s[i];
        if (c == L'\\') {
            ++i;
            if (i >= s.size()) break;
            if (::iswalpha(s[i])) {
                size_t j = i;
                while (j < s.size() && ::iswalpha(s[j])) ++j;
                const std::wstring name = s.substr(i, j - i);
                i = j;
                HandleCommand(name, s, i, out, multiline, depth);
                continue;
            }
            const wchar_t next = s[i++];
            switch (next) {
                case L'\\':
                    out += multiline ? L"\n" : L" ; ";
                    break;
                case L'{': out.push_back(L'{'); break;
                case L'}': out.push_back(L'}'); break;
                case L'%': out.push_back(L'%'); break;
                case L'$': out.push_back(L'$'); break;
                case L'&': out.push_back(L'&'); break;
                case L'#': out.push_back(L'#'); break;
                case L'_': out.push_back(L'_'); break;
                case L'|': out += L"‖"; break;
                case L' ': out.push_back(L' '); break;
                case L',': out += L"\u2009"; break; // thin space
                case L':': out += L"\u2009"; break;
                case L';': out.push_back(L' '); break;
                case L'!': break;                    // negative thin space
                case L'~': out.push_back(L' '); break;
                default:
                    // Unknown escaped punctuation: drop the backslash, keep the
                    // character (\, \% and friends are the common cases above).
                    out.push_back(next);
                    break;
            }
            continue;
        }
        if (c == L'^' || c == L'_') {
            ++i;
            const std::wstring g = ReadGroup(s, i);
            out += Script(ConvertImpl(g, false, depth + 1), c == L'^');
            continue;
        }
        if (c == L'&') {
            // Alignment marker outside an environment: keep a separator rather
            // than a literal ampersand.
            out.push_back(L' ');
            ++i;
            continue;
        }
        if (c == L'~') {
            out.push_back(L' ');
            ++i;
            continue;
        }
        if (c == L'\n' || c == L'\r') {
            if (multiline) {
                if (out.empty() || out.back() != L'\n') out.push_back(L'\n');
            } else if (!out.empty() && out.back() != L' ') {
                out.push_back(L' ');
            }
            ++i;
            continue;
        }
        out.push_back(c);
        ++i;
    }
    return out;
}

std::wstring Convert(const std::wstring& s, bool multiline) {
    return ConvertImpl(s, multiline, 0);
}

} // namespace

std::wstring MathToDisplay(const std::wstring& latex, bool multiline) {
    return Trim(Convert(latex, multiline));
}

namespace {

// MicroTeX rasterizes at a supersampled size; the bitmap is blitted back down
// to the logical size so glyph edges stay smooth on 100% and 200% displays.
constexpr float kMathSuperSample = 2.0f;

uint32_t ArgbOf(const wui::Color& c) {
    const auto channel = [](float v) {
        return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    return (channel(c.a) << 24) | (channel(c.r) << 16) | (channel(c.g) << 8) | channel(c.b);
}

// Bounded cache: preview paints on every scroll/hover frame, so re-typesetting
// the same formula each time would be the single most expensive part of a frame.
std::unordered_map<std::wstring, MathBitmap>& MathCache() {
    static std::unordered_map<std::wstring, MathBitmap> cache;
    return cache;
}

// MicroTeX's parser recurses over nested groups; a stack overflow is a fatal
// process exit that no catch(...) can intercept, so reject pathological nesting
// before handing the formula to the typesetter and use the bounded text path.
bool MathSourceTooDeep(const std::wstring& s) {
    if (s.size() > 64u * 1024u) return true;
    int depth = 0;
    for (wchar_t c : s) {
        if (c == L'{' || c == L'[' || c == L'(') {
            if (++depth > 64) return true;
        } else if (c == L'}' || c == L']' || c == L')') {
            if (depth > 0) --depth;
        }
    }
    return false;
}

// Returns the rendered formula at `logicalSize`, or nullptr when MicroTeX cannot
// typeset it (missing resources, malformed source), in which case the caller
// falls back to the Unicode-text renderer.
const MathBitmap* GetMathBitmap(const std::wstring& latex, float logicalSize, uint32_t argb) {
    if (MathSourceTooDeep(latex)) return nullptr;
    std::wstring key = latex;
    key += L"|";
    key += std::to_wstring(static_cast<int>(std::lround(logicalSize * 4.0f)));
    key += L"|";
    key += std::to_wstring(argb);
    auto& cache = MathCache();
    const auto it = cache.find(key);
    if (it != cache.end()) return &it->second;
    MathBitmap image;
    if (!RenderMathBitmap(latex, logicalSize * kMathSuperSample, argb, image)) return nullptr;
    image.width /= kMathSuperSample;
    image.height /= kMathSuperSample;
    image.baseline /= kMathSuperSample;
    if (cache.size() > 128) cache.clear();
    return &cache.emplace(std::move(key), std::move(image)).first->second;
}

// Fallback used when MicroTeX is unavailable: the LaTeX subset translated to
// Unicode and laid out with the host text engine.
void PaintMathText(wui::PaintCtx& ctx, const std::wstring& latex, const wui::Rect& rect,
                   const wui::Color& color, float fontSize, bool block) {
    const std::wstring text = MathToDisplay(latex);
    if (text.empty()) return;
    const float size = block ? fontSize * 1.15f : fontSize;
    // Split rendered rows so \begin{aligned} / matrices stack instead of
    // relying on the text layout's wrapping. Single-line formulas keep one
    // DrawText call, which also keeps the recording-based tests exact.
    std::vector<std::wstring> lines;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t nl = text.find(L'\n', start);
        if (nl == std::wstring::npos) {
            lines.push_back(text.substr(start));
            break;
        }
        lines.push_back(text.substr(start, nl - start));
        start = nl + 1;
    }
    if (lines.size() == 1) {
        ctx.DrawText(text, rect, color, size, wui::WeightNormal,
                     block ? wui::TextAlign::Center : wui::TextAlign::Left,
                     L"Cambria Math");
        return;
    }
    const float count = static_cast<float>(lines.size());
    const float lineH = std::max(size * 1.05f, std::min(size * 1.5f, rect.h / count));
    const float total = lineH * count;
    float y = rect.y + std::max(0.0f, (rect.h - total) * 0.5f);
    for (const std::wstring& line : lines) {
        ctx.DrawText(line, wui::Rect{rect.x, y, rect.w, lineH}, color, size,
                     wui::WeightNormal,
                     block ? wui::TextAlign::Center : wui::TextAlign::Left,
                     L"Cambria Math");
        y += lineH;
    }
}

} // namespace

void PaintMath(wui::PaintCtx& ctx, const std::wstring& latex, const wui::Rect& rect,
               const wui::Color& color, float fontSize, bool block) {
    const std::wstring expr = Trim(latex);
    if (expr.empty()) return;
    const float baseSize = block ? fontSize * 1.15f : fontSize;
    // A theme token has no concrete colour until a backend resolves it, and the
    // bitmap cache needs real pixels; callers pass a resolved colour, and an
    // unresolved token keeps using the text path (the backend resolves it).
    if (color.token == wui::Token::None) {
        const uint32_t argb = ArgbOf(color);
        const MathBitmap* image = GetMathBitmap(expr, baseSize, argb);
        if (image != nullptr) {
            // A formula wider than its column shrinks to fit instead of spilling out.
            // The second lookup may evict the cache, so the first pointer is never
            // touched again after it.
            if (rect.w > 1.0f && image->width > rect.w) {
                const float factor = std::max(0.25f, rect.w / image->width);
                image = GetMathBitmap(expr, baseSize * factor, argb);
            }
            if (image != nullptr && image->width > 0.0f && image->height > 0.0f) {
                float x = block ? rect.x + (rect.w - image->width) * 0.5f : rect.x;
                if (block && x < rect.x) x = rect.x;
                const float y = rect.y + (rect.h - image->height) * 0.5f;
                ctx.DrawBitmap(&image->bitmap,
                               wui::Rect{x, y, image->width, image->height});
                return;
            }
        }
    }
    PaintMathText(ctx, latex, rect, color, fontSize, block);
}

bool MeasureInlineMath(const std::wstring& latex, float fontSize, const wui::Color& color,
                       float* width, float* height) {
    if (color.token != wui::Token::None) return false;
    const std::wstring expr = Trim(latex);
    if (expr.empty()) return false;
    const MathBitmap* image = GetMathBitmap(expr, fontSize, ArgbOf(color));
    if (image == nullptr || image->width <= 0.0f || image->height <= 0.0f) return false;
    if (width != nullptr) *width = image->width;
    if (height != nullptr) *height = image->height;
    return true;
}

void PaintInlineMath(wui::PaintCtx& ctx, const std::wstring& latex, const wui::Rect& rect,
                     const wui::Color& color, float fontSize) {
    if (color.token == wui::Token::None) {
        const std::wstring expr = Trim(latex);
        if (!expr.empty()) {
            if (const MathBitmap* image = GetMathBitmap(expr, fontSize, ArgbOf(color))) {
                if (image->width > 0.0f && image->height > 0.0f) {
                    const float y = rect.y + (rect.h - image->height) * 0.5f;
                    ctx.DrawBitmap(&image->bitmap,
                                   wui::Rect{rect.x, y, image->width, image->height});
                    return;
                }
            }
        }
    }
    // Fallback: the Unicode substitution painted by the host text engine.
    const std::wstring text = MathToDisplay(latex, false);
    if (text.empty()) return;
    ctx.DrawText(text, rect, color, fontSize, wui::WeightNormal, wui::TextAlign::Left,
                 L"Cambria Math");
}

} // namespace jrim
