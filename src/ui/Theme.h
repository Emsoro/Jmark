// SPDX-License-Identifier: MIT
// Theme palette ported from the first Jmark edition, plus a new default
// eye-care palette informed by velora's forest theme and solomd's sepia paper.
#pragma once

#include "Core.h"

namespace jrim {

enum class Theme : unsigned char { Paper, EyeCare, Neon, Bloom, Lilac, Mocha, Dark };

constexpr Theme kDefaultTheme = Theme::Paper;

wui::Color Rgb(unsigned hex);
const wchar_t* ThemeName(Theme theme);
const wchar_t* ThemeShortName(Theme theme);
Theme CycleTheme(Theme theme);
bool ThemeIsDark(Theme theme);
wui::ThemePalette MakeThemePalette(Theme theme);

// Search / mark band colours derived from the active theme's accent so the
// highlights belong to the palette instead of clashing with it.
struct SearchPalette {
    wui::Color match;    // ordinary search hit
    wui::Color current;  // focused hit
    wui::Color mark;     // bookmarked hit
};
SearchPalette MakeSearchPalette(Theme theme);

} // namespace jrim
