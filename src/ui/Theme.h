// SPDX-License-Identifier: MIT
// Theme palette ported from the first Jmark edition, plus a new default
// eye-care palette informed by velora's forest theme and solomd's sepia paper.
#pragma once

#include <array>

#include "Core.h"

namespace jrim {

enum class Theme : unsigned char {
    Paper, EyeCare, Neon, Bloom, Lilac, Mocha, Dark,
    // 内部专用：PDF 导出/打印的「耀金」配色（白底、中性墨、暗金标题、少量金点缀）。
    // 不进入 CycleTheme 循环，界面主题切换永远不会落到它上面。
    GoldPrint,
};

constexpr Theme kDefaultTheme = Theme::Paper;

// 界面可选的 7 套颜色主题（视图菜单直选；不含内部 GoldPrint）。
inline constexpr std::array<Theme, 7> kVisibleThemes = {
    Theme::Paper, Theme::EyeCare, Theme::Neon, Theme::Bloom,
    Theme::Lilac, Theme::Mocha, Theme::Dark,
};

wui::Color Rgb(unsigned hex);
const wchar_t* ThemeName(Theme theme);
const wchar_t* ThemeShortName(Theme theme);
Theme CycleTheme(Theme theme);
bool ThemeIsDark(Theme theme);
wui::ThemePalette MakeThemePalette(Theme theme);

// 耀金（PDF 导出）专用：调色板与几个不走 Token 的点缀色。
// MakeGoldPrintPalette() == MakeThemePalette(Theme::GoldPrint)。
wui::ThemePalette MakeGoldPrintPalette();
namespace goldprint {
inline const wui::Color HeadingInk = {0x3A / 255.0f, 0x2F / 255.0f, 0x1E / 255.0f, 1.0f,
                                      wui::Token::None};   // #3A2F1E 暗金偏黑标题
inline const wui::Color LinkInk = {0x8A / 255.0f, 0x6D / 255.0f, 0x3B / 255.0f, 1.0f,
                                   wui::Token::None};      // #8A6D3B 链接深金
inline const wui::Color TableHeaderFill = {0xF3 / 255.0f, 0xF1 / 255.0f, 0xEC / 255.0f, 1.0f,
                                           wui::Token::None}; // #F3F1EC 表头浅灰底
} // namespace goldprint

// Search / mark band colours derived from the active theme's accent so the
// highlights belong to the palette instead of clashing with it.
struct SearchPalette {
    wui::Color match;    // ordinary search hit
    wui::Color current;  // focused hit
    wui::Color mark;     // bookmarked hit
};
SearchPalette MakeSearchPalette(Theme theme);

} // namespace jrim
