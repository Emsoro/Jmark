// SPDX-License-Identifier: MIT
#include "Theme.h"

namespace jrim {
namespace {

struct HexPalette {
    unsigned appBg;
    unsigned cardBg;
    unsigned border;
    unsigned text;
    unsigned textMuted;
    unsigned textFaint;
    unsigned accent;
    unsigned onAccent;
    unsigned control;
    unsigned controlHover;
    unsigned controlPressed;
    unsigned selection;
};

// First edition CSS variables: --bg / --bg-elevated / --line / --text /
// --text-muted / --text-faint / --brand / --brand-on / --bg-sunken /
// --hover / --active / --selection (frontend/css/themes.css).
constexpr HexPalette kNeon = {
    0xF4F7FC, 0xFFFFFF, 0xDCE6F5, 0x101828, 0x4E5F76, 0x7E8FA6,
    0x0A66C2, 0xFFFFFF, 0xE9F0FA, 0xE9F0FA, 0xDCE7F7, 0xCFE3FA};

constexpr HexPalette kBloom = {
    0xFFF7F9, 0xFFFFFF, 0xF1DEE5, 0x3B2A33, 0x7F6775, 0x947E8A,
    0xC2255C, 0xFFFFFF, 0xFCEFF3, 0xFCEFF3, 0xF8E1E8, 0xF9D3E0};

constexpr HexPalette kLilac = {
    0xF7F6FB, 0xFFFFFF, 0xE7E1F4, 0x1E1A2B, 0x615B72, 0x8B85A0,
    0x6A45EC, 0xFFFFFF, 0xF3EFFD, 0xF3EFFD, 0xE9E2FB, 0xE3DBFB};

constexpr HexPalette kMocha = {
    0xFBF7F3, 0xFFFFFF, 0xF0E4D8, 0x3A2E26, 0x7A675A, 0x94816F,
    0x96563D, 0xFFFFFF, 0xF6EFE8, 0xF6EFE8, 0xEFE4D8, 0xF0DCCD};

// Default paper theme tuned against ScreenShot_2026-12-10_150139_742.png:
// sampled background #FCFCFA, chrome #FDFFFC, text #303831 -- a barely tinted
// off-white with a restrained green accent instead of a heavy straw colour.
constexpr HexPalette kPaper = {
    0xFCFCFA, 0xFDFFFC, 0xE6EAE2, 0x303831, 0x5E6B62, 0x96A097,
    0x2F8A5B, 0xFFFFFF, 0xF3F5F0, 0xEAEFE8, 0xDFE8DC, 0xE4F0E2};

// Velora forest (0xfdfffc / 0xf5f8f3 / 0x303831 / 0x287a3d / 0xdcecd6)
// blended with solomd sepia's low-glare paper reading tone.
constexpr HexPalette kEyeCare = {
    0xF2F6EF, 0xF8FBF6, 0xD7E2D2, 0x2F3A32, 0x5D6B60, 0x8B998D,
    0x3E7A54, 0xF7FCF7, 0xE8F0E5, 0xDCE9D7, 0xCFDFC9, 0xD5E8CE};

// Dracula palette (draculatheme.com): soft blue-grey background #282a36, warm
// off-white text #f8f8f2, comment #6272a4 and purple accent #bd93f9 instead of
// a harsh black-on-white look.
constexpr HexPalette kObsidian = {
    0x21222C, 0x282A36, 0x44475A, 0xF8F8F2, 0xB9BDD6, 0x6272A4,
    0xBD93F9, 0x282A36, 0x2B2D3A, 0x383B4D, 0x44475A, 0x44475A};

const HexPalette& HexFor(Theme theme) {
    switch (theme) {
        case Theme::Neon:   return kNeon;
        case Theme::Bloom:  return kBloom;
        case Theme::Lilac:  return kLilac;
        case Theme::Mocha:  return kMocha;
        case Theme::Dark:   return kObsidian;
        case Theme::Paper:  return kPaper;
        case Theme::EyeCare:
        default:            return kEyeCare;
    }
}

} // namespace

wui::Color Rgb(unsigned hex) {
    return wui::Color{static_cast<float>((hex >> 16) & 0xFF) / 255.0f,
                      static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
                      static_cast<float>(hex & 0xFF) / 255.0f,
                      1.0f, wui::Token::None};
}

const wchar_t* ThemeName(Theme theme) {
    switch (theme) {
        case Theme::Paper:   return L"宣纸";
        case Theme::EyeCare: return L"薄荷";
        case Theme::Neon:    return L"霓虹蓝";
        case Theme::Bloom:   return L"晨樱";
        case Theme::Lilac:   return L"薰衣草";
        case Theme::Mocha:   return L"奶咖";
        case Theme::Dark:    return L"曜石";
    }
    return L"宣纸";
}

const wchar_t* ThemeShortName(Theme theme) {
    switch (theme) {
        case Theme::Paper:   return L"宣纸";
        case Theme::EyeCare: return L"薄荷";
        case Theme::Neon:    return L"霓虹";
        case Theme::Bloom:   return L"晨樱";
        case Theme::Lilac:   return L"薰衣";
        case Theme::Mocha:   return L"奶咖";
        case Theme::Dark:    return L"曜石";
    }
    return L"宣纸";
}

Theme CycleTheme(Theme theme) {
    switch (theme) {
        case Theme::Paper:   return Theme::EyeCare;
        case Theme::EyeCare: return Theme::Neon;
        case Theme::Neon:    return Theme::Bloom;
        case Theme::Bloom:   return Theme::Lilac;
        case Theme::Lilac:   return Theme::Mocha;
        case Theme::Mocha:   return Theme::Dark;
        case Theme::Dark:    return Theme::Paper;
    }
    return Theme::Paper;
}

bool ThemeIsDark(Theme theme) { return theme == Theme::Dark; }

wui::ThemePalette MakeThemePalette(Theme theme) {
    if (theme == Theme::Dark) return wui::DarkPalette();
    const HexPalette& h = HexFor(theme);
    wui::ThemePalette p = wui::LightPalette();
    const auto set = [&](wui::Token token, unsigned hex) {
        p.colors[static_cast<int>(token)] = Rgb(hex);
    };
    set(wui::Token::AppBackground, h.appBg);
    set(wui::Token::CardBackground, h.cardBg);
    set(wui::Token::CardBorder, h.border);
    set(wui::Token::TextPrimary, h.text);
    set(wui::Token::TextSecondary, h.textMuted);
    set(wui::Token::TextDisabled, h.textFaint);
    set(wui::Token::Accent, h.accent);
    set(wui::Token::TextOnAccent, h.onAccent);
    set(wui::Token::ControlFill, h.control);
    set(wui::Token::ControlFillHover, h.controlHover);
    set(wui::Token::ControlFillPressed, h.controlPressed);
    set(wui::Token::Selection, h.selection);
    return p;
}

} // namespace jrim
