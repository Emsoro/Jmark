// SPDX-License-Identifier: MIT
// NOTE: named MathRender (not Math.h) so /I<src/md> cannot shadow <math.h>.
// Lightweight LaTeX-subset renderer. No KaTeX/MathJax dependency: common
// commands are translated to Unicode and laid out with DirectWrite.
#pragma once

#include <string>

#include "Core.h"

namespace jrim {

std::wstring MathToDisplay(const std::wstring& latex, bool multiline = true);

// Draws a math expression. `block` centres and enlarges it.
void PaintMath(wui::PaintCtx& ctx, const std::wstring& latex, const wui::Rect& rect,
               const wui::Color& color, float fontSize, bool block);

} // namespace jrim
