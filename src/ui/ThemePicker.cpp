// SPDX-License-Identifier: MIT
#include "ThemePicker.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace jrim {
namespace {

constexpr wchar_t kUiFont[] = L"";

wui::Color WithAlpha(wui::Color c, float a) {
    c.a = std::clamp(a, 0.0f, 1.0f);
    c.token = wui::Token::None;
    return c;
}

wui::Color MixColor(const wui::Color& a, const wui::Color& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return wui::Color{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                      a.b + (b.b - a.b) * t, 1.0f, wui::Token::None};
}

const wui::Color kWhite{1.0f, 1.0f, 1.0f, 1.0f, wui::Token::None};
const wui::Color kBlack{0.0f, 0.0f, 0.0f, 1.0f, wui::Token::None};
// Cool ivory-card shadow tint (matches docs/webstyle rgba(186,188,194)).
const wui::Color kShadowCool{0.729f, 0.737f, 0.761f, 1.0f, wui::Token::None};

float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

wui::Color TokenColor(const wui::ThemePalette& p, wui::Token t) {
    return p.colors[static_cast<int>(t)];
}

float Luma(const wui::Color& c) {
    return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b;
}

// Theme palettes are fixed per theme; build them once instead of per card/frame.
const wui::ThemePalette& ThemePal(size_t index) {
    static const std::array<wui::ThemePalette, 7> kPalettes = [] {
        std::array<wui::ThemePalette, 7> out{};
        for (size_t i = 0; i < kVisibleThemes.size(); ++i) {
            out[i] = MakeThemePalette(kVisibleThemes[i]);
        }
        return out;
    }();
    return kPalettes[index];
}

} // namespace

ThemePickerLayer::ThemePickerLayer(Theme initialTheme, wui::Point anchor)
    : committedTheme_(initialTheme), activeTheme_(initialTheme), anchor_(anchor) {
    keyFocus_ = 0;
    for (size_t i = 0; i < kVisibleThemes.size(); ++i) {
        if (kVisibleThemes[i] == initialTheme) keyFocus_ = static_cast<int>(i);
    }
    ComputeLayout();
}

ThemePickerLayer::~ThemePickerLayer() {
    if (activeTheme_ != committedTheme_ && OnPreviewTheme) OnPreviewTheme(committedTheme_);
}

void ThemePickerLayer::SetBounds(const wui::Rect& bounds) {
    if (bounds.x == bounds_.x && bounds.y == bounds_.y &&
        bounds.w == bounds_.w && bounds.h == bounds_.h) {
        return; // layout only depends on bounds; skip redundant recompute per frame
    }
    bounds_ = bounds;
    ComputeLayout();
}

void ThemePickerLayer::ComputeLayout() {
    // One centered horizontal row of seven narrow cards with generous margins.
    constexpr float kBaseW = 86.0f, kBaseH = 196.0f, kBaseGap = 18.0f;
    constexpr float kTotalBase = 7.0f * kBaseW + 6.0f * kBaseGap; // 710 DIP
    const float fitW = (bounds_.w - 48.0f) / kTotalBase;
    const float fitH = (bounds_.h - 112.0f) / kBaseH;
    fit_ = std::clamp(std::min(std::min(fitW, fitH), 1.06f), 0.30f, 1.06f);

    cardW_ = kBaseW * fit_;
    cardH_ = kBaseH * fit_;
    gapX_ = kBaseGap * fit_;
    const float totalW = 7.0f * cardW_ + 6.0f * gapX_;
    const float rowX = std::max(24.0f, (bounds_.w - totalW) * 0.5f);

    // Vertically center the row, leaving a quiet caption strip above it.
    const float captionRoom = 44.0f * fit_;
    const float bottomRoom = 16.0f * fit_;
    const float idealRowY = bounds_.h * 0.5f - cardH_ * 0.5f + captionRoom * 0.5f;
    const float minRowY = captionRoom + 8.0f;
    const float maxRowY = std::max(minRowY, bounds_.h - cardH_ - bottomRoom - 8.0f);
    const float rowY = std::clamp(idealRowY, minRowY, maxRowY);

    rowRect_ = {rowX, rowY, totalW, cardH_};
    const float topEdge = std::max(4.0f, rowY - captionRoom - 10.0f * fit_);
    const float botEdge = std::min(bounds_.Bottom() - 4.0f, rowY + cardH_ + bottomRoom);
    stageRect_ = {std::max(0.0f, rowX - 16.0f * fit_), topEdge,
                  std::min(totalW + 32.0f * fit_, bounds_.w - std::max(0.0f, rowX - 16.0f * fit_)),
                  std::max(cardH_, botEdge - topEdge)};
}

wui::Rect ThemePickerLayer::SwatchRect(size_t index) const {
    const float x = rowRect_.x + static_cast<float>(index) * (cardW_ + gapX_);
    return {x, rowRect_.y, cardW_, cardH_};
}

int ThemePickerLayer::SwatchAt(const wui::Point& p) const {
    for (size_t i = 0; i < kVisibleThemes.size(); ++i) {
        if (SwatchRect(i).Inflate(4.0f * fit_).Contains(p)) return static_cast<int>(i);
    }
    return -1;
}

wui::Rect ThemePickerLayer::VisualCardRect(size_t index) const {
    const wui::Rect baseR = SwatchRect(index);
    const float lift = liftPos_[index];
    float s = 1.0f + 0.022f * lift;
    float dy = -7.0f * fit_ * lift;
    // Quiet staggered slide-in from the right (26 DIP, eased, never fly-across).
    const float enterT = EaseOutCubic((time_ - 0.018f * static_cast<float>(index)) / 0.32f);
    const float slideX = (1.0f - enterT) * 26.0f * fit_;
    // On dismiss the cards gently recede as they fade, so the exit feels fluid.
    if (commitTimer_ > 0.0f) {
        const float t = 1.0f - std::clamp(commitTimer_ / 0.36f, 0.0f, 1.0f);
        const float ease = t * t * (3.0f - 2.0f * t);
        s *= 1.0f - 0.035f * ease;
        dy += 6.0f * fit_ * ease;
    }
    return {baseR.x + baseR.w * 0.5f - baseR.w * s * 0.5f + slideX,
            baseR.Bottom() + dy - baseR.h * s, baseR.w * s, baseR.h * s};
}

void ThemePickerLayer::ApplyThemeToScreen(Theme theme) {
    activeTheme_ = theme;
    if (OnPreviewTheme) OnPreviewTheme(theme);
}

void ThemePickerLayer::RestoreCommitted() {
    if (activeTheme_ != committedTheme_) ApplyThemeToScreen(committedTheme_);
}

void ThemePickerLayer::SetPreviewIndex(int index) {
    // Debounce global colour changes: rapid sweeps never flash the whole window.
    index = std::clamp(index, -1, static_cast<int>(kVisibleThemes.size()) - 1);
    if (!candidateActive_ || candidateIndex_ != index) {
        candidateActive_ = true;
        candidateIndex_ = index;
        candidateTimer_ = 0.0f;
    }
}

void ThemePickerLayer::Cancel() {
    if (!active_) return;
    commitTimer_ = 0.0f;
    candidateTimer_ = 0.0f;
    candidateActive_ = false;
    hoverIndex_ = -1;
    hoverAnimIndex_ = -1;
    hoverAge_ = 0.0f;
    previewIndex_ = -1;
    RestoreCommitted();
    active_ = false;
}

void ThemePickerLayer::CommitIndex(size_t index) {
    if (!active_ || index >= kVisibleThemes.size()) return;
    const Theme theme = kVisibleThemes[index];
    committedTheme_ = theme;
    candidateActive_ = false;
    candidateTimer_ = 0.0f;
    previewIndex_ = static_cast<int>(index);
    keyFocus_ = static_cast<int>(index);
    hoverIndex_ = static_cast<int>(index);
    ApplyThemeToScreen(theme);
    if (OnCommitTheme) OnCommitTheme(theme);

    commitTimer_ = 0.36f;
    liftVel_[index] += 1.2f; // subtle tactile tap response
}

void ThemePickerLayer::Tick(float dt) {
    if (!active_) return;
    dt = std::clamp(dt, 0.0f, 0.1f);
    time_ += dt;

    // Track how long the current card has been hovered: the dot wave plays a
    // gentle ripple for ~2.4s, then rests so an idle hover stops repainting.
    if (hoverIndex_ >= 0) {
        if (hoverIndex_ != hoverAnimIndex_) {
            hoverAnimIndex_ = hoverIndex_;
            hoverAge_ = 0.0f;
        }
        hoverAge_ += dt;
    } else {
        hoverAnimIndex_ = -1;
        hoverAge_ = 0.0f;
    }

    const bool hasSelection = hoverIndex_ >= 0;
    for (size_t i = 0; i < 7; ++i) {
        const float target = (static_cast<int>(i) == hoverIndex_) ? 1.0f : 0.0f;
        // Nearly critically damped spring: smooth lift, no cartoon overshoot.
        liftVel_[i] += (target - liftPos_[i]) * 210.0f * dt;
        liftVel_[i] *= std::exp(-17.0f * dt);
        liftPos_[i] += liftVel_[i] * dt;

        const float dimTarget = (hasSelection && static_cast<int>(i) != hoverIndex_) ? 1.0f : 0.0f;
        dimPos_[i] += (dimTarget - dimPos_[i]) * std::min(1.0f, dt * 11.0f);
    }

    // Debounced whole-editor preview: only apply once the pointer settles.
    if (candidateActive_ && commitTimer_ <= 0.0f) {
        const int appliedIdx = (activeTheme_ == committedTheme_)
                                   ? -1
                                   : ([&]() {
                                          for (size_t i = 0; i < kVisibleThemes.size(); ++i) {
                                              if (kVisibleThemes[i] == activeTheme_) return static_cast<int>(i);
                                          }
                                          return -1;
                                      })();
        if (candidateIndex_ == appliedIdx) {
            candidateActive_ = false;
            candidateTimer_ = 0.0f;
            previewIndex_ = appliedIdx;
        } else {
            candidateTimer_ += dt;
            const float delay = candidateIndex_ >= 0 ? 0.18f : 0.14f;
            if (candidateTimer_ >= delay) {
                candidateActive_ = false;
                candidateTimer_ = 0.0f;
                previewIndex_ = candidateIndex_;
                if (candidateIndex_ >= 0) {
                    ApplyThemeToScreen(kVisibleThemes[static_cast<size_t>(candidateIndex_)]);
                } else {
                    RestoreCommitted();
                }
            }
        }
    }

    if (commitTimer_ > 0.0f) {
        commitTimer_ -= dt;
        if (commitTimer_ <= 0.0f) {
            commitTimer_ = 0.0f;
            active_ = false;
        }
    }
}

bool ThemePickerLayer::NeedsAnimation() const {
    if (!active_) return false;
    if (time_ < 0.46f) return true;                // entrance + caption fade-in
    if (commitTimer_ > 0.0f) return true;           // dismiss animation
    if (candidateActive_) return true;              // debounce timer still counting
    if (hoverIndex_ >= 0 &&
        (hoverAnimIndex_ != hoverIndex_ || hoverAge_ < 2.45f)) {
        return true; // spring lift + dot ripple on the newly hovered card
    }
    for (size_t i = 0; i < 7; ++i) {
        const float liftTarget = (static_cast<int>(i) == hoverIndex_) ? 1.0f : 0.0f;
        if (std::fabs(liftTarget - liftPos_[i]) > 0.002f ||
            std::fabs(liftVel_[i]) > 0.015f) {
            return true;
        }
        const float dimTarget =
            (hoverIndex_ >= 0 && static_cast<int>(i) != hoverIndex_) ? 1.0f : 0.0f;
        if (std::fabs(dimTarget - dimPos_[i]) > 0.002f) return true;
    }
    return false;
}

bool ThemePickerLayer::OnPointerDown(const wui::Point& p) {
    if (!active_) return true;
    const int idx = SwatchAt(p);
    if (idx >= 0 && commitTimer_ <= 0.0f) {
        CommitIndex(static_cast<size_t>(idx));
        return true;
    }
    if (commitTimer_ <= 0.0f) Cancel();
    else active_ = false;
    return true;
}

void ThemePickerLayer::OnPointerMove(const wui::Point& p) {
    if (!active_) return;
    keyboardMode_ = false;
    const int idx = SwatchAt(p);
    hoverIndex_ = idx;
    if (commitTimer_ > 0.0f) return;
    SetPreviewIndex(idx);
}

void ThemePickerLayer::MoveSelection(int delta) {
    if (commitTimer_ > 0.0f) {
        commitTimer_ = 0.0f;
    }
    const int n = static_cast<int>(kVisibleThemes.size());
    keyFocus_ = (keyFocus_ + delta % n + n) % n;
    keyboardMode_ = true;
    hoverIndex_ = keyFocus_;
    SetPreviewIndex(keyFocus_);
}

bool ThemePickerLayer::OnKeyDown(int vk, int modifiers) {
    if (!active_) return false;
    switch (vk) {
        case wui::KeyEscape:
            Cancel();
            return true;
        case wui::KeyLeft:
        case wui::KeyUp:
            MoveSelection(-1);
            return true;
        case wui::KeyRight:
        case wui::KeyDown:
            MoveSelection(1);
            return true;
        case wui::KeyReturn:
            CommitIndex(static_cast<size_t>(std::clamp(keyFocus_, 0, 6)));
            return true;
        case wui::KeyTab:
            MoveSelection((modifiers & wui::ModShift) ? -1 : 1);
            return true;
        default:
            return true; // swallow so typing never reaches the document underneath
    }
}

void ThemePickerLayer::PaintCaption(wui::PaintCtx& ctx, const wui::ThemePalette& palette,
                                    float alpha) {
    const float u = fit_;
    const wui::Color accent = TokenColor(palette, wui::Token::Accent);
    const float cx = rowRect_.x + rowRect_.w * 0.5f;
    const float y = rowRect_.y - 38.0f * u;
    const float size = std::clamp(13.5f * u, 10.0f, 14.5f);

    ctx.PushOpacity(alpha);
    ctx.DrawTextSingleLine(ThemeName(activeTheme_),
                           {cx - 160.0f * u, y, 320.0f * u, 22.0f * u},
                           accent, size, wui::WeightSemiBold,
                           wui::TextAlign::Center, kUiFont);
    ctx.PopOpacity();
}

void ThemePickerLayer::PaintCardFace(wui::PaintCtx& ctx, const wui::Rect& r,
                                     size_t index, float lift) {
    lift = std::clamp(lift, 0.0f, 1.2f);
    const Theme theme = kVisibleThemes[index];
    const wui::ThemePalette& p = ThemePal(index);
    const float u = r.w / 86.0f; // 86 DIP base design width
    // Gentle parallax on the inner elements while the card is floating.
    const float innerDy = -1.4f * u * lift;

    const wui::Color appBg = TokenColor(p, wui::Token::AppBackground);
    const wui::Color cardBg = TokenColor(p, wui::Token::CardBackground);
    const wui::Color border = TokenColor(p, wui::Token::CardBorder);
    const wui::Color accent = TokenColor(p, wui::Token::Accent);
    const wui::Color text = TokenColor(p, wui::Token::TextPrimary);
    const wui::Color muted = TokenColor(p, wui::Token::TextSecondary);
    const wui::Color control = TokenColor(p, wui::Token::ControlFill);
    const wui::Color selection = TokenColor(p, wui::Token::Selection);

    // Card body: the theme's elevated surface with a delicate top light wash.
    const bool dark = Luma(appBg) < 0.45f;
    ctx.FillRoundRect(r, 12.0f * u, cardBg);
    ctx.FillRoundRect({r.x + 1.0f * u, r.y + 1.0f * u, r.w - 2.0f * u, r.h * 0.44f},
                      11.0f * u, WithAlpha(kWhite, dark ? 0.035f : 0.16f));
    // Thin gloss along the top edge, fading at both ends (webstyle .white-card::after).
    const float gloss = dark ? 0.22f : 0.82f;
    ctx.DrawLine({r.x + 10.0f * u, r.y + 1.0f * u}, {r.x + 22.0f * u, r.y + 1.0f * u},
                 WithAlpha(kWhite, gloss * 0.22f), 1.0f * u);
    ctx.DrawLine({r.x + 22.0f * u, r.y + 1.0f * u}, {r.Right() - 22.0f * u, r.y + 1.0f * u},
                 WithAlpha(kWhite, gloss), 1.0f * u);
    ctx.DrawLine({r.Right() - 22.0f * u, r.y + 1.0f * u}, {r.Right() - 10.0f * u, r.y + 1.0f * u},
                 WithAlpha(kWhite, gloss * 0.22f), 1.0f * u);

    ctx.PushClip(r);

    // A quiet miniature of the theme's own surfaces: page tint, selection wash,
    // control fill and ink -- accent is only a small dot of punctuation.
    const float inset = 6.0f * u;
    const wui::Rect hero{r.x + inset, r.y + inset, r.w - inset * 2.0f, 106.0f * u};
    ctx.FillRoundRect(hero, 8.0f * u, appBg);
    ctx.StrokeRect(hero, WithAlpha(border, 0.55f), std::max(0.7f, 0.8f * u), 8.0f * u);

    ctx.FillRoundRect({hero.x + 9.0f * u, hero.y + 12.0f * u + innerDy,
                       hero.w * (0.60f + 0.06f * lift), 11.0f * u},
                      5.5f * u, selection);
    ctx.FillRoundRect({hero.x + 9.0f * u, hero.y + 32.0f * u + innerDy * 0.75f,
                       hero.w - 18.0f * u, 36.0f * u},
                      6.0f * u, control);
    ctx.FillRoundRect({hero.x + 14.0f * u, hero.y + 43.0f * u + innerDy * 0.75f,
                       2.4f * u, 14.0f * u},
                      1.2f * u, accent);
    ctx.FillRoundRect({hero.x + 20.0f * u, hero.y + 44.0f * u + innerDy * 0.75f,
                       hero.w * 0.48f, 3.2f * u},
                      1.6f * u, WithAlpha(muted, 0.55f));
    ctx.FillRoundRect({hero.x + 20.0f * u, hero.y + 52.0f * u + innerDy * 0.75f,
                       hero.w * 0.32f, 3.2f * u},
                      1.6f * u, WithAlpha(muted, 0.35f));
    // Accent as a small punctuation capsule, never a heavy fill.
    ctx.FillRoundRect({hero.x + 9.0f * u, hero.Bottom() - 18.0f * u + innerDy * 0.5f,
                       20.0f * u + 4.0f * u * lift, 5.0f * u},
                      2.5f * u, accent);

    // Committed theme gets a subtle check badge at the hero's top-right.
    if (theme == committedTheme_) {
        const float bcx = hero.Right() - 13.0f * u, bcy = hero.y + 13.0f * u, br = 6.5f * u;
        ctx.FillEllipse({bcx - br, bcy - br, br * 2.0f, br * 2.0f}, WithAlpha(accent, 0.85f));
        ctx.DrawLine({bcx - 2.8f * u, bcy + 0.2f * u}, {bcx - 0.7f * u, bcy + 2.3f * u},
                     WithAlpha(dark ? kBlack : kWhite, 0.96f), 1.4f * u);
        ctx.DrawLine({bcx - 0.7f * u, bcy + 2.3f * u}, {bcx + 3.0f * u, bcy - 2.1f * u},
                     WithAlpha(dark ? kBlack : kWhite, 0.96f), 1.4f * u);
    }

    const float tx = r.x + 12.0f * u;
    const float tw = r.w - 24.0f * u;

    // Theme name and a short accent hairline -- no verbose example copy.
    const float nameDy = -1.6f * u * lift;
    ctx.DrawTextSingleLine(ThemeName(theme),
                           {tx, hero.Bottom() + 10.0f * u + nameDy, tw, 23.0f * u},
                           text, std::clamp(13.5f * u, 10.0f, 14.5f),
                           wui::WeightSemiBold, wui::TextAlign::Left, kUiFont);
    ctx.FillRoundRect({tx, hero.Bottom() + 36.0f * u + nameDy,
                       (14.0f + 5.0f * lift) * u, 2.0f * u},
                      1.0f * u, accent);

    // Palette beads: the theme's accent, selection, control and ink tones.
    // On hover they bob in a gentle staggered wave, then ease to rest.
    const wui::Color beads[4] = {accent, selection, control, text};
    const float waveFade = std::clamp(1.0f - hoverAge_ / 2.4f, 0.0f, 1.0f);
    const float waveAmp = lift * waveFade * waveFade; // eases out cleanly
    for (int b = 0; b < 4; ++b) {
        const float phase = time_ * 5.2f - static_cast<float>(b) * 0.72f;
        const float wave = std::sin(phase);
        const float rad = (3.6f + 0.45f * waveAmp * (0.5f + 0.5f * wave)) * u;
        const float cx = tx + 5.0f * u + static_cast<float>(b) * 12.0f * u
                         + 0.6f * u * waveAmp * std::cos(phase);
        const float cy = r.Bottom() - 16.0f * u - waveAmp * (1.8f + 1.6f * wave) * u;
        const wui::Rect br{cx - rad, cy - rad, rad * 2.0f, rad * 2.0f};
        ctx.FillEllipse(br, beads[b]);
        ctx.StrokeRect(br, WithAlpha(border, 0.65f), std::max(0.7f, 0.8f * u), rad);
    }

    ctx.PopClip();
    ctx.StrokeRect(r, WithAlpha(border, 0.62f), std::max(0.8f, 1.0f * u), 12.0f * u);
}

void ThemePickerLayer::PaintSwatch(wui::PaintCtx& ctx, size_t index, float alpha,
                                   const wui::ThemePalette& editorPalette) {
    const Theme theme = kVisibleThemes[index];
    const wui::ThemePalette& p = ThemePal(index);
    const wui::Color accent = TokenColor(p, wui::Token::Accent);

    const float enterT = EaseOutCubic((time_ - 0.018f * static_cast<float>(index)) / 0.32f);
    if (enterT <= 0.001f) return;

    const wui::Rect card = VisualCardRect(index);
    const float u = card.w / 86.0f;
    const float lift = std::max(0.0f, liftPos_[index]);
    const float dim = dimPos_[index];

    // All cards keep their full colour; resting cards only yield a hair of opacity.
    ctx.PushOpacity(alpha * enterT * (1.0f - 0.05f * dim));

    // Machined ivory-card shadow: a crisp contact edge plus stepped 3 / 7 / 14 DIP
    // cool-gray cast layers (dark ink on the dark stage), detaching on hover.
    const bool darkStage = Luma(TokenColor(editorPalette, wui::Token::AppBackground)) < 0.45f;
    const wui::Color shadowCol = darkStage ? kBlack : kShadowCool;
    const float shadowMul = darkStage ? 1.35f : 1.0f;
    const float shadowScale = 1.0f + 0.35f * lift;
    const float shadowBoost = (1.0f + 0.45f * lift) * shadowMul;
    struct ShadowLayer { float dy, spread, a; };
    constexpr ShadowLayer kLayers[] = {
        {12.5f, 7.5f, 0.045f},
        { 8.5f, 3.8f, 0.075f},
        { 5.0f, 1.8f, 0.110f},
        { 2.5f, 0.6f, 0.180f},
        { 1.0f, 0.0f, 0.300f},
    };
    for (const auto& s : kLayers) {
        const float spread = s.spread * u * shadowScale;
        const wui::Rect sr = card.Inflate(spread);
        const float dy = s.dy * u * shadowScale;
        ctx.FillRoundRect({sr.x, sr.y + dy, sr.w, sr.h},
                          12.0f * u + spread * 0.5f,
                          WithAlpha(shadowCol, s.a * shadowBoost));
    }

    // Barely-there accent aura behind the focused card (no neon bloom).
    if (lift > 0.02f) {
        for (int k = 2; k >= 0; --k) {
            const float expand = (5.0f + k * 7.0f) * u;
            ctx.FillRoundRect(card.Inflate(expand), 12.0f * u + expand * 0.5f,
                              WithAlpha(accent, (0.032f - k * 0.009f) * std::min(1.0f, lift)));
        }
    }

    PaintCardFace(ctx, card, index, lift);

    // Focused card gets a whisper of accent on its hairline border.
    if (lift > 0.02f) {
        ctx.StrokeRect(card, WithAlpha(accent, 0.42f * std::min(1.0f, lift)),
                       std::max(0.9f, 1.3f * u), 12.0f * u);
    }

    ctx.PopOpacity();
}

void ThemePickerLayer::Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) {
    const float openAlpha = EaseOutCubic(time_ / 0.22f);
    const float closeFade = commitTimer_ > 0.0f
                                ? EaseOutCubic(std::clamp(commitTimer_ / 0.32f, 0.0f, 1.0f))
                                : 1.0f;
    // No scrim: the editor stays crisp and unobscured; the cards carry the stage.
    PaintCaption(ctx, palette, openAlpha * closeFade);

    int committedIdx = 0;
    for (size_t i = 0; i < kVisibleThemes.size(); ++i) {
        if (kVisibleThemes[i] == committedTheme_) committedIdx = static_cast<int>(i);
    }
    const int hotIdx = hoverIndex_;
    for (size_t i = 0; i < kVisibleThemes.size(); ++i) {
        if (static_cast<int>(i) == hotIdx) continue;
        float fade = openAlpha;
        if (commitTimer_ > 0.0f) {
            // The chosen card lingers a hair longer than its neighbours.
            const float stagger = std::abs(static_cast<int>(i) - committedIdx) * 0.012f;
            fade *= EaseOutCubic(std::clamp((commitTimer_ - stagger) / (0.36f - stagger), 0.0f, 1.0f));
        }
        PaintSwatch(ctx, i, fade, palette);
    }
    if (hotIdx >= 0 && hotIdx < static_cast<int>(kVisibleThemes.size())) {
        const size_t i = static_cast<size_t>(hotIdx);
        const float fade = commitTimer_ > 0.0f
                               ? openAlpha * EaseOutCubic(std::clamp(commitTimer_ / 0.36f, 0.0f, 1.0f))
                               : openAlpha;
        PaintSwatch(ctx, i, fade, palette); // hovered on top
    }
}

} // namespace jrim
