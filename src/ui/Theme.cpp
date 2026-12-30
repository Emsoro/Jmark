// SPDX-License-Identifier: MIT
#include "Theme.h"

#include <algorithm>
#include <cmath>

namespace jrim {
namespace {

struct Hsl {
    float h = 0.0f;
    float s = 0.0f;
    float l = 0.0f;
};

Hsl ToHsl(const wui::Color& c) {
    const float maxC = std::max({c.r, c.g, c.b});
    const float minC = std::min({c.r, c.g, c.b});
    const float l = (maxC + minC) * 0.5f;
    const float d = maxC - minC;
    if (d < 1e-5f) return {0.0f, 0.0f, l};
    const float s = d / (1.0f - std::fabs(2.0f * l - 1.0f));
    float h = 0.0f;
    if (maxC == c.r) h = std::fmod((c.g - c.b) / d + 6.0f, 6.0f);
    else if (maxC == c.g) h = (c.b - c.r) / d + 2.0f;
    else h = (c.r - c.g) / d + 4.0f;
    return {h * 60.0f, std::clamp(s, 0.0f, 1.0f), l};
}

wui::Color FromHsl(const Hsl& hsl) {
    const float h = std::fmod(std::fmod(hsl.h, 360.0f) + 360.0f, 360.0f) / 60.0f;
    const float c = (1.0f - std::fabs(2.0f * hsl.l - 1.0f)) * hsl.s;
    const float x = c * (1.0f - std::fabs(std::fmod(h, 2.0f) - 1.0f));
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 1.0f) { r = c; g = x; }
    else if (h < 2.0f) { r = x; g = c; }
    else if (h < 3.0f) { g = c; b = x; }
    else if (h < 4.0f) { g = x; b = c; }
    else if (h < 5.0f) { r = x; b = c; }
    else { r = c; b = x; }
    const float m = hsl.l - c * 0.5f;
    return {std::clamp(r + m, 0.0f, 1.0f), std::clamp(g + m, 0.0f, 1.0f),
            std::clamp(b + m, 0.0f, 1.0f), 1.0f, wui::Token::None};
}

wui::Color MixColor(const wui::Color& a, const wui::Color& b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
            1.0f, wui::Token::None};
}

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
// off-white with a pale sage accent (distinct from 素白's Word-blue accent).
constexpr HexPalette kPaper = {
    0xFCFCFA, 0xFDFFFC, 0xE6EAE2, 0x303831, 0x5E6B62, 0x96A097,
    0x74917A, 0xFFFFFF, 0xF3F5F0, 0xEAEFE8, 0xDFE8DC, 0xE4F0E2};

// 素白: Word-like clean white page. Pure white canvas and cards, neutral dark
// gray ink, hairline gray borders and a restrained Word-blue accent with a
// pale-blue selection; no green or sepia tint on the reading surface.
constexpr HexPalette kWordWhite = {
    0xFFFFFF, 0xFFFFFF, 0xE1E4E8, 0x262626, 0x595959, 0x8C8C8C,
    0x2B579A, 0xFFFFFF, 0xF3F4F6, 0xE9EBEE, 0xDADDE2, 0xD8E6F7};

// Obsidian: a couture palette instead of the Dracula it used to borrow. Black
// #1A1A1A carries the page, ivory #F5F0E8 the text, champagne #E0C9A6 the
// secondary ink and antique gold #A88D5C the accent. Everything in between is a
// blend of those four, so the theme never drifts blue or violet.
constexpr HexPalette kObsidian = {
    0x1A1A1A, 0x232019, 0x3B342A, 0xF5F0E8, 0xC3B394, 0x8C7F68,
    0xA88D5C, 0x1A1A1A, 0x201E1A, 0x2B2721, 0x3A342A, 0x453A26};

// 耀金（PDF 导出专用，白底）：中性墨与浅灰底纹为主，金色只做小面积点睛。
// 标题的暗金偏黑 #3A2F1E 与链接的深金 #8A6D3B 在 Widgets.cpp 的绘制分支里单独指定。
constexpr HexPalette kGoldPrint = {
    0xFFFFFF, 0xFFFFFF, 0xE6E3DC, 0x262421, 0x6B6863, 0x9A968F,
    0xB08D4B, 0xFFFFFF, 0xF7F6F3, 0xF3F1EC, 0xECEAE4, 0xF1ECE1};

const HexPalette& HexFor(Theme theme) {
    switch (theme) {
        case Theme::Neon:     return kNeon;
        case Theme::Bloom:    return kBloom;
        case Theme::Lilac:    return kLilac;
        case Theme::Mocha:    return kMocha;
        case Theme::Dark:     return kObsidian;
        case Theme::GoldPrint: return kGoldPrint;
        case Theme::Paper:    return kPaper;
        case Theme::EyeCare:
        default:              return kWordWhite;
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
        case Theme::EyeCare: return L"素白";
        case Theme::Neon:    return L"霓虹蓝";
        case Theme::Bloom:   return L"晨樱";
        case Theme::Lilac:   return L"薰衣草";
        case Theme::Mocha:   return L"奶咖";
        case Theme::Dark:    return L"曜石";
        case Theme::GoldPrint: return L"耀金";
    }
    return L"宣纸";
}

const wchar_t* ThemeShortName(Theme theme) {
    switch (theme) {
        case Theme::Paper:   return L"宣纸";
        case Theme::EyeCare: return L"素白";
        case Theme::Neon:    return L"霓虹";
        case Theme::Bloom:   return L"晨樱";
        case Theme::Lilac:   return L"薰衣";
        case Theme::Mocha:   return L"奶咖";
        case Theme::Dark:    return L"曜石";
        case Theme::GoldPrint: return L"耀金";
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
        case Theme::GoldPrint: return Theme::Paper; // 打印色不入循环，防御性兜底
    }
    return Theme::Paper;
}

bool ThemeIsDark(Theme theme) { return theme == Theme::Dark; }

wui::ThemePalette MakeThemePalette(Theme theme) {
    // Dark starts from the framework's dark defaults so shadows and scrims stay
    // dark, but every visible surface comes from the table below -- the stock
    // dark palette is a Dracula blue-grey that no longer matches the theme.
    wui::ThemePalette p = theme == Theme::Dark ? wui::DarkPalette()
                                               : wui::LightPalette();
    const HexPalette& h = HexFor(theme);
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

wui::ThemePalette MakeGoldPrintPalette() {
    return MakeThemePalette(Theme::GoldPrint);
}

SearchPalette MakeSearchPalette(Theme theme) {
    const wui::ThemePalette p = MakeThemePalette(theme);
    const wui::Color accent = p.colors[static_cast<int>(wui::Token::Accent)];
    const wui::Color bg = p.colors[static_cast<int>(wui::Token::AppBackground)];
    const Hsl ah = ToHsl(accent);
    const Hsl complement{ah.h + 180.0f, ah.s, ah.l};
    if (ThemeIsDark(theme)) {
        // Dark themes keep the bands dark enough for the ivory text to stay
        // crisp: blend the accent (and its complement) into the page colour.
        const wui::Color markHue = FromHsl({complement.h, std::clamp(ah.s * 1.2f, 0.40f, 0.80f), 0.45f});
        return {MixColor(bg, accent, 0.34f), MixColor(bg, accent, 0.62f),
                MixColor(bg, markHue, 0.55f)};
    }
    // Light themes use pastel tints of the accent for hits and a pastel
    // complement for marks; dark text keeps its contrast on all three.
    const wui::Color white{1.0f, 1.0f, 1.0f, 1.0f, wui::Token::None};
    const wui::Color markTint = FromHsl(
        {complement.h, std::clamp(ah.s * 0.85f, 0.25f, 0.85f), 0.76f});
    return {MixColor(white, accent, 0.38f), MixColor(white, accent, 0.60f), markTint};
}

} // namespace jrim
