// SPDX-License-Identifier: MIT
// Apple-style theme picker ("主题色卡"). A centered row of seven narrow,
// palette-forward swatch cards floats cleanly over the editor with no scrim.
// Every card keeps its full colour; hover gently lifts and outlines one card
// while the editor previews that theme after a short settle delay so sweeping
// the pointer never flashes. Click commits (persists); Esc restores.
#pragma once

#include <cstddef>
#include <functional>

#include "Core.h"
#include "Overlay.h"
#include "Theme.h"

namespace jrim {

class ThemePickerLayer final : public wui::OverlayLayer {
public:
    ThemePickerLayer(Theme initialTheme, wui::Point anchor);
    ~ThemePickerLayer() override;

    void SetBounds(const wui::Rect& bounds);
    void Tick(float dt);
    // True while entrance/spring/debounce/dismiss/dot-wave motion still needs
    // frames; when false the host can skip ticking and repainting entirely.
    bool NeedsAnimation() const;

    Theme CommittedTheme() const { return committedTheme_; }
    Theme ActiveTheme() const { return activeTheme_; }
    int HoveredIndex() const { return hoverIndex_; }
    int PreviewIndex() const { return previewIndex_; }

    // Stage rect enclosing the caption and the row of 7 cards.
    wui::Rect PanelRect() const { return stageRect_; }
    wui::Rect RowBandRect() const { return rowRect_; }
    // Unscaled base rectangle of swatch `index` (hit-testing and tests use this).
    wui::Rect SwatchRect(size_t index) const;
    int SwatchAt(const wui::Point& p) const;

    void Cancel();
    void CommitIndex(size_t index);

    wui::Rect Bounds() const override { return bounds_; }
    void Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    bool OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point&) override {}
    void OnPointerMove(const wui::Point& p) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool Active() const override { return active_; }
    bool LightDismiss() const override { return true; }
    bool IsModal() const override { return false; }
    std::wstring AutomationName() const override { return L"主题色卡选择器"; }

    std::function<void(Theme)> OnPreviewTheme; // live preview (never persisted)
    std::function<void(Theme)> OnCommitTheme;  // commit (persisted)

private:
    void ComputeLayout();
    void ApplyThemeToScreen(Theme theme);
    void RestoreCommitted();
    void SetPreviewIndex(int index);
    void MoveSelection(int delta);
    void PaintCaption(wui::PaintCtx& ctx, const wui::ThemePalette& palette, float alpha);
    void PaintCardFace(wui::PaintCtx& ctx, const wui::Rect& r, size_t index, float lift);
    void PaintSwatch(wui::PaintCtx& ctx, size_t index, float alpha,
                     const wui::ThemePalette& editorPalette);
    // Card rectangle including the gentle slide-in entrance and spring lift.
    wui::Rect VisualCardRect(size_t index) const;

    Theme committedTheme_;
    Theme activeTheme_;
    wui::Point anchor_{};
    wui::Rect bounds_{0.0f, 0.0f, 1200.0f, 860.0f};
    wui::Rect stageRect_{}, rowRect_{};

    float fit_ = 1.0f; // uniform card size factor (keeps all 7 in one row)
    float cardW_ = 108.0f, cardH_ = 190.0f, gapX_ = 16.0f;

    int hoverIndex_ = -1;            // card hover visual (immediate)
    int previewIndex_ = -1;          // preview currently applied to the window
    int candidateIndex_ = -1;        // debounced target (-1 = revert to committed)
    float candidateTimer_ = 0.0f;
    bool candidateActive_ = false;
    int keyFocus_ = 0;
    bool keyboardMode_ = false;

    // Critically-damped spring so the lift feels physical without cartoon bounce.
    float liftPos_[7] = {};
    float liftVel_[7] = {};
    float dimPos_[7] = {}; // 0 = focused, 1 = resting (subtle opacity only)

    float time_ = 0.0f;
    float commitTimer_ = 0.0f;
    bool active_ = true;
    int hoverAnimIndex_ = -1; // card whose dot wave is currently playing
    float hoverAge_ = 0.0f;   // seconds since that card was hovered
};

} // namespace jrim
