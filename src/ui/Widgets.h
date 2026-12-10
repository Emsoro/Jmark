// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Core.h"
#include "Widget.h"

#include "AppState.h"

namespace jrim {

constexpr float kTitleHeight = 40.0f;

// ---------------------------------------------------------------------------
// Self-drawn title bar. The host keeps a native caption hit-test for the empty
// middle band (Aero Snap / double-click), and returns HTCLIENT for everything
// this widget reports interactive.
// ---------------------------------------------------------------------------
class TitleBarWidget final : public wui::Widget {
public:
    explicit TitleBarWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;

    bool IsInteractive(float x, float y) const;
    std::function<void(int, wui::Point)> OnMenu;   // menu id -> screen-space anchor
    std::function<void()> OnWindowButton;          // -1 min, 0 max, 1 close (via tag)

    void SetWindowButtonHandler(std::function<void(int)> h) { onWindowButton_ = std::move(h); }
    void SetModeButtonHandler(std::function<void(int)> h) { onModeButton_ = std::move(h); }

private:
    int Hit(float x, float y) const;
    std::shared_ptr<AppState> state_;
    int hover_ = 0;
    int pressed_ = 0;
    std::function<void(int)> onWindowButton_;
    std::function<void(int)> onModeButton_;
    std::shared_ptr<const wui::Bitmap> icon_;
    mutable bool iconTried_ = false;
};

// ---------------------------------------------------------------------------
// Command bar: file actions, view modes, table helpers, theme.
// ---------------------------------------------------------------------------
class ToolBarWidget final : public wui::Widget {
public:
    explicit ToolBarWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;

    std::function<void(int, wui::Point)> OnMenu;

private:
    struct Button { float x; float w; const wchar_t* label; Command command; };
    int Hit(float x, float y) const;
    std::vector<Button> Buttons() const;

    std::shared_ptr<AppState> state_;
    int hover_ = -1;
    int pressed_ = -1;
};

// ---------------------------------------------------------------------------
// Source editor: virtualised lines, per-token colouring, caret/selection,
// clipboard, inverse-op undo. The TextBuffer is the single source of truth.
// ---------------------------------------------------------------------------
class SourceEditorWidget final : public wui::Widget {
public:
    explicit SourceEditorWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    bool OnPointerWheel(float deltaLines) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool OnChar(wchar_t ch) override;
    bool Focusable() const override { return true; }
    void RevealCaret();
    wui::CompositionCaret ImeCaret() const override;
    void SetComposition(const std::wstring& text) override;
    void CommitComposition(const std::wstring& text) override;
    void CancelComposition() override;
    bool Composing() const override { return !composition_.empty(); }

private:
    size_t LineAt(float y) const;
    float LineY(size_t line) const;
    std::pair<size_t, float> CharAt(size_t line, float x, const wui::ThemePalette& palette) const;
    float CaretX(size_t offset, const wui::ThemePalette& palette) const;
    float ContentHeight() const;
    void ApplyScroll(float value);
    void MoveCaretTo(size_t offset, bool extend);
    void SelectAll();
    void InsertText(const std::string& utf8);

    std::shared_ptr<AppState> state_;
    bool selecting_ = false;
    bool scrolling_ = false;
    float dragStartY_ = 0.0f;
    float dragStartScroll_ = 0.0f;
    std::wstring composition_;
};

// ---------------------------------------------------------------------------
// Rendered preview. Virtualised by the Fenwick row index; only visible blocks
// are parsed into inline runs and laid out. Table helpers are hit-tested here.
// ---------------------------------------------------------------------------
class PreviewWidget final : public wui::Widget {
public:
    explicit PreviewWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    bool OnPointerWheel(float deltaLines) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool OnChar(wchar_t ch) override;
    bool Focusable() const override { return true; }
    wui::CompositionCaret ImeCaret() const override;
    void SetComposition(const std::wstring& text) override;
    void CommitComposition(const std::wstring& text) override;
    void CancelComposition() override;
    bool Composing() const override { return !composition_.empty(); }

private:
    struct LayoutCache {
        uint64_t key = 0;
        float height = 0.0f;
    };
    struct Hot {
        size_t block = static_cast<size_t>(-1);
        size_t row = 0;
        size_t col = 0;
        int button = 0;   // 1 row+, 2 row-, 3 col+, 4 col-
        wui::Rect rect{};
    };
    struct TableGeom {
        size_t block = static_cast<size_t>(-1);
        wui::Rect rect{};
        std::vector<float> colX;
        std::vector<float> rowY;
        size_t cols = 0;
        size_t rows = 0;
    };
    struct EditRow {
        size_t line = 0;
        size_t contentStart = 0; // absolute offset after block marker
        float top = 0.0f;
        float height = 0.0f;
        float fontSize = 0.0f;
        int weight = 0;
        float textLeft = 0.0f;
    };

    float PaintBlock(wui::PaintCtx& ctx, const wui::ThemePalette& palette,
                     const Block& block, float y, float width);
    Hot HitHelper(float x, float y) const;
    Hot TableCellAt(float x, float y) const;
    float ContentHeight() const;
    void ApplyScroll(float value);
    std::shared_ptr<const wui::Bitmap> LoadPreviewImage(const std::string& src);
    float PaintImage(wui::PaintCtx& ctx, const std::string& markup,
                     float y, float width);
    float TextLeft() const;
    float TextWidth() const;
    size_t CaretFromPoint(const wui::Point& p) const;
    size_t TableSourceLine(const Hot& cell) const;
    size_t TableCellCaret(const Hot& cell, const wui::Point& p) const;
    void AddTableEditRows(const Block& block, float fallbackY, float fallbackHeight);
    void SyncCaretView();

    std::shared_ptr<AppState> state_;
    std::unordered_map<std::string, std::shared_ptr<const wui::Bitmap>> imageCache_;
    std::vector<LayoutCache> cache_;
    std::vector<Hot> hots_;
    Hot hover_{};
    TableGeom table_{};
    bool scrolling_ = false;
    float dragStartY_ = 0.0f;
    float dragStartScroll_ = 0.0f;
    std::vector<EditRow> editRows_;
    std::wstring composition_;
    float caretX_ = 0.0f;
    float caretY_ = 0.0f;
};

class SplitterWidget final : public wui::Widget {
public:
    explicit SplitterWidget(std::shared_ptr<AppState> state);
    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    bool Focusable() const override { return false; }
private:
    std::shared_ptr<AppState> state_;
    bool dragging_ = false;
};

class StatusBarWidget final : public wui::Widget {
public:
    explicit StatusBarWidget(std::shared_ptr<AppState> state);
    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
private:
    std::shared_ptr<AppState> state_;
};

class FindBarWidget final : public wui::Widget {
public:
    explicit FindBarWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool OnChar(wchar_t ch) override;
    bool Focusable() const override { return true; }
    wui::CompositionCaret ImeCaret() const override;
    void SetComposition(const std::wstring& text) override;
    void CommitComposition(const std::wstring& text) override;
    void CancelComposition() override;
    bool Composing() const override { return !composition_.empty(); }

private:
    enum class Field { None, Find, Replace };
    enum class Button { None, TabFind, TabReplace, TabMark, Regex, Prev, Next,
                        ReplaceOne, ReplaceAll, AddMark, RemoveMark, Close };

    void SearchNext(bool forward);
    void CommitSearch();
    Button Hit(const wui::Point& p) const;
    wui::Rect FieldRect(Field field) const;
    std::wstring& ActiveText();

    std::shared_ptr<AppState> state_;
    std::wstring composition_;
    Field activeField_ = Field::Find;
};

// ---------------------------------------------------------------------------
// Modal confirm dialog, hosted on the Werfs overlay layer. Used instead of a
// native MessageBox so the two prompts match the editor's own visual language.
// ---------------------------------------------------------------------------
class ConfirmDialog final : public wui::OverlayLayer {
public:
    using Result = std::function<void(int)>; // 0 = yes / 1 = no / 2 = cancel

    ConfirmDialog(const std::wstring& title, const std::wstring& message,
                  const std::vector<std::wstring>& buttons, Result onResult);

    wui::Rect Bounds() const override { return bounds_; }
    void SetBounds(const wui::Rect& bounds) { bounds_ = bounds; }
    void Paint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    bool OnPointerDown(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    bool OnKeyDown(int vk, int modifiers) override;
    bool Active() const override { return active_; }
    bool LightDismiss() const override { return false; }

    void Dismiss(int result);

private:
    wui::Rect ButtonAt(size_t index) const;
    int Hit(const wui::Point& p) const;

    std::wstring title_;
    std::wstring message_;
    std::vector<std::wstring> buttons_;
    Result onResult_;
    wui::Rect bounds_{};
    bool active_ = true;
    int pressed_ = -1;
    int hovered_ = -1;
};

// ---------------------------------------------------------------------------
// Welcome page: centred Jmark landing view shown when no document is open.
// ---------------------------------------------------------------------------
struct WelcomeRecent {
    std::wstring name;
    std::wstring path;
};

class WelcomeWidget final : public wui::Widget {
public:
    explicit WelcomeWidget(std::shared_ptr<AppState> state);

    void OnPaint(wui::PaintCtx& ctx, const wui::ThemePalette& palette) override;
    void OnPointerDown(const wui::Point& p) override;
    void OnPointerMove(const wui::Point& p) override;
    void OnPointerUp(const wui::Point& p) override;

    void SetRecent(std::vector<WelcomeRecent> recent);
    std::function<void()> OnNew;
    std::function<void()> OnOpen;
    std::function<void()> OnDemo;
    std::function<void(const std::wstring&)> OnRecent;

private:
    struct Hit { int kind = 0; size_t index = 0; };
    Hit HitAt(const wui::Point& p) const;
    std::shared_ptr<AppState> state_;
    std::vector<WelcomeRecent> recent_;
    std::vector<wui::Rect> buttonRects_;
    std::vector<wui::Rect> recentRects_;
    int hover_ = -1;
    int pressed_ = -1;
};

// ---------------------------------------------------------------------------
// Root: manual layout of the six strips. Also answers the host's caption query.
// ---------------------------------------------------------------------------
class RootWidget final : public wui::Widget {
public:
    RootWidget(std::shared_ptr<AppState> state, std::shared_ptr<TitleBarWidget> title,
               std::shared_ptr<ToolBarWidget> tools, std::shared_ptr<SourceEditorWidget> source,
               std::shared_ptr<PreviewWidget> preview, std::shared_ptr<SplitterWidget> splitter,
               std::shared_ptr<StatusBarWidget> status, std::shared_ptr<FindBarWidget> find,
               std::shared_ptr<WelcomeWidget> welcome);

    void OnPaint(wui::PaintCtx&, const wui::ThemePalette&) override {}
    wui::Size Measure(const wui::Size& available) override;
    void Arrange(const wui::Rect& rect) override;
    bool IsCaptionPoint(float x, float y) const;

private:
    std::shared_ptr<AppState> state_;
    std::shared_ptr<TitleBarWidget> title_;
    std::shared_ptr<ToolBarWidget> tools_;
    std::shared_ptr<SourceEditorWidget> source_;
    std::shared_ptr<PreviewWidget> preview_;
    std::shared_ptr<SplitterWidget> splitter_;
    std::shared_ptr<StatusBarWidget> status_;
    std::shared_ptr<FindBarWidget> find_;
    std::shared_ptr<WelcomeWidget> welcome_;
    wui::Size available_{};
};

} // namespace jrim
