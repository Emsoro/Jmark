// SPDX-License-Identifier: MIT
// Bridge between Jmark and the vendored MicroTeX (cLaTeXMath) typesetter.
// MicroTeX draws through the abstract tex::Graphics2D / tex::Font /
// tex::TextLayout interfaces; MicroTexWin32.cpp implements them on GDI+ and
// rasterizes a typeset formula into a wui::Bitmap that PaintMath can blit with
// PaintCtx::DrawBitmap. Keeping the TeX types out of this header means the
// rest of Jmark never sees <latex.h> or its `tex::Rect`/`tex::Point` names.
#pragma once

#include <cstdint>
#include <string>

#include "Core.h"

namespace jrim {

struct MathBitmap {
    wui::Bitmap bitmap;
    // Logical (DIP) size of the bitmap, already divided by the supersampling
    // factor that RenderMathBitmap renders at.
    float width = 0.0f;
    float height = 0.0f;
    // Distance from the top of the bitmap down to the formula baseline, in DIPs.
    float baseline = 0.0f;
};

// Starts GDI+ and loads the TeX resource bundle (fonts) once. False when the
// bundle cannot be located, which makes PaintMath fall back to plain text.
bool MathEngineReady();

// Typesets `latex` at `pixelSize` (in pixels, baseline-to-baseline unit used by
// MicroTeX) and rasterizes it with `argb` (0xAARRGGBB) on a transparent
// background. Returns false on a parse error or a missing glyph resource; the
// caller then falls back to the Unicode-text renderer.
bool RenderMathBitmap(const std::wstring& latex, float pixelSize, uint32_t argb,
                      MathBitmap& out);

} // namespace jrim
