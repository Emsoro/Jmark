// SPDX-License-Identifier: MIT
#include "MathRender.h"

#include <unordered_map>
#include <wctype.h>

namespace jrim {
namespace {

const std::unordered_map<std::wstring, std::wstring>& Symbols() {
    static const std::unordered_map<std::wstring, std::wstring> table = {
        {L"alpha", L"α"}, {L"beta", L"β"}, {L"gamma", L"γ"}, {L"delta", L"δ"},
        {L"epsilon", L"ε"}, {L"zeta", L"ζ"}, {L"eta", L"η"}, {L"theta", L"θ"},
        {L"iota", L"ι"}, {L"kappa", L"κ"}, {L"lambda", L"λ"}, {L"mu", L"μ"},
        {L"nu", L"ν"}, {L"xi", L"ξ"}, {L"pi", L"π"}, {L"rho", L"ρ"},
        {L"sigma", L"σ"}, {L"tau", L"τ"}, {L"upsilon", L"υ"}, {L"phi", L"φ"},
        {L"chi", L"χ"}, {L"psi", L"ψ"}, {L"omega", L"ω"},
        {L"Gamma", L"Γ"}, {L"Delta", L"Δ"}, {L"Theta", L"Θ"}, {L"Lambda", L"Λ"},
        {L"Xi", L"Ξ"}, {L"Pi", L"Π"}, {L"Sigma", L"Σ"}, {L"Phi", L"Φ"},
        {L"Psi", L"Ψ"}, {L"Omega", L"Ω"},
        {L"times", L"×"}, {L"cdot", L"·"}, {L"pm", L"±"}, {L"mp", L"∓"},
        {L"div", L"÷"}, {L"leq", L"≤"}, {L"le", L"≤"}, {L"geq", L"≥"}, {L"ge", L"≥"},
        {L"neq", L"≠"}, {L"ne", L"≠"}, {L"approx", L"≈"}, {L"equiv", L"≡"},
        {L"propto", L"∝"}, {L"infty", L"∞"}, {L"partial", L"∂"}, {L"nabla", L"∇"},
        {L"sum", L"∑"}, {L"prod", L"∏"}, {L"int", L"∫"}, {L"iint", L"∬"},
        {L"sqrt", L"√"}, {L"angle", L"∠"}, {L"perp", L"⊥"}, {L"parallel", L"∥"},
        {L"in", L"∈"}, {L"notin", L"∉"}, {L"subset", L"⊂"}, {L"subseteq", L"⊆"},
        {L"cup", L"∪"}, {L"cap", L"∩"}, {L"emptyset", L"∅"}, {L"forall", L"∀"},
        {L"exists", L"∃"}, {L"neg", L"¬"}, {L"land", L"∧"}, {L"lor", L"∨"},
        {L"rightarrow", L"→"}, {L"to", L"→"}, {L"leftarrow", L"←"},
        {L"Rightarrow", L"⇒"}, {L"Leftarrow", L"⇐"}, {L"leftrightarrow", L"↔"},
        {L"uparrow", L"↑"}, {L"downarrow", L"↓"}, {L"ldots", L"…"}, {L"dots", L"…"},
        {L"degree", L"°"}, {L"prime", L"′"}, {L"hbar", L"ℏ"}, {L"ell", L"ℓ"},
        {L"mathbb{R}", L"ℝ"}, {L"mathbb{N}", L"ℕ"}, {L"mathbb{Z}", L"ℤ"},
    };
    return table;
}

std::wstring Group(const std::wstring& s, size_t& i) {
    if (i >= s.size()) return {};
    std::wstring out;
    if (s[i] == L'{') {
        int depth = 0;
        for (; i < s.size(); ++i) {
            if (s[i] == L'{') ++depth;
            if (s[i] == L'}') {
                --depth;
                if (depth == 0) { ++i; break; }
            }
            out.push_back(s[i]);
        }
    } else {
        out.push_back(s[i++]);
    }
    return out;
}

} // namespace

std::wstring MathToDisplay(const std::wstring& latex) {
    std::wstring out;
    for (size_t i = 0; i < latex.size();) {
        const wchar_t c = latex[i];
        if (c == L'\\') {
            ++i;
            if (i >= latex.size()) break;
            if (latex[i] == L'f' && latex.compare(i, 4, L"frac") == 0) {
                i += 4;
                const std::wstring a = Group(latex, i);
                const std::wstring b = Group(latex, i);
                out += L"(" + MathToDisplay(a) + L")/(" + MathToDisplay(b) + L")";
                continue;
            }
            if (latex.compare(i, 4, L"text") == 0) {
                i += 4;
                out += Group(latex, i);
                continue;
            }
            if (latex.compare(i, 2, L"left") == 0) { i += 4; continue; }
            if (latex.compare(i, 5, L"right") == 0) { i += 5; continue; }
            if (latex[i] == L'{' || latex[i] == L'}') { out.push_back(latex[i++]); continue; }
            if (latex[i] == L' ' || latex[i] == L',' || latex[i] == L';') {
                out.push_back(latex[i++]);
                continue;
            }
            size_t j = i;
            while (j < latex.size() && ::iswalpha(latex[j])) ++j;
            const std::wstring name = latex.substr(i, j - i);
            const auto& table = Symbols();
            auto it = table.find(name);
            if (it != table.end()) out += it->second;
            else out += name;
            i = j;
            continue;
        }
        if (c == L'^' || c == L'_') {
            ++i;
            const std::wstring g = Group(latex, i);
            const std::wstring disp = MathToDisplay(g);
            if (c == L'^') {
                const std::wstring sup = L"⁰¹²³⁴⁵⁶⁷⁸⁹";
                std::wstring mapped;
                for (wchar_t ch : disp) {
                    if (ch >= L'0' && ch <= L'9') mapped.push_back(sup[ch - L'0']);
                    else if (ch == L'+') mapped.push_back(L'⁺');
                    else if (ch == L'-') mapped.push_back(L'⁻');
                    else mapped.push_back(ch);
                }
                out += mapped;
            } else {
                out += disp;
            }
            continue;
        }
        out.push_back(c);
        ++i;
    }
    return out;
}

void PaintMath(wui::PaintCtx& ctx, const std::wstring& latex, const wui::Rect& rect,
               const wui::Color& color, float fontSize, bool block) {
    const std::wstring text = MathToDisplay(latex);
    if (text.empty()) return;
    ctx.DrawText(text, rect, color, block ? fontSize * 1.15f : fontSize,
                 wui::WeightNormal, block ? wui::TextAlign::Center : wui::TextAlign::Left,
                 L"Cambria Math");
}

} // namespace jrim

