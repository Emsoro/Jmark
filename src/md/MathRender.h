// SPDX-License-Identifier: MIT
// NOTE: named MathRender (not Math.h) so /I<src/md> cannot shadow <math.h>.
// Math typesetting: MicroTeX (third_party/microtex) parses LaTeX and rasterizes
// it through the GDI+ bridge in MicroTexWin32.cpp; PaintMath blits the cached
// bitmap and falls back to a Unicode approximation (MathToDisplay) when the
// TeX resource bundle is missing.
#pragma once

#include <string>

#include "Core.h"

namespace jrim {

// LaTeX-subset to readable Unicode text. Used for inline fallback and as the
// no-resources fallback of PaintMath; the primary renderer is MicroTeX.
std::wstring MathToDisplay(const std::wstring& latex, bool multiline = true);

// Draws a math expression. `block` centres and enlarges it.
void PaintMath(wui::PaintCtx& ctx, const std::wstring& latex, const wui::Rect& rect,
               const wui::Color& color, float fontSize, bool block);

// Inline formulas ($...$): the painter and the hit-tester both ask for the same
// typeset size so wrapping never disagrees. `color` must be a resolved colour
// (no theme token). Returns false when the formula cannot be typeset, in which
// case callers render MathToDisplay() as ordinary text.
bool MeasureInlineMath(const std::wstring& latex, float fontSize, const wui::Color& color,
                       float* width, float* height);

// Paints an inline formula at the left edge of `rect`, vertically centred in
// `rect.h`. Falls back to the Unicode text renderer when typesetting fails.
void PaintInlineMath(wui::PaintCtx& ctx, const std::wstring& latex, const wui::Rect& rect,
                     const wui::Color& color, float fontSize);

} // namespace jrim
