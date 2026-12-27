// SPDX-License-Identifier: MIT
// A borderless Win32 host for Werfs: self-drawn title bar, native Aero Snap,
// D2D/DirectWrite painting, DPI-aware input dispatch and a 16 ms frame pump.
// Werfs itself is left untouched.
#pragma once

#include <windows.h>
#undef DrawText
#undef CreateWindow
#undef GetMessage

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Core.h"
#include "Overlay.h"
#include "Shortcuts.h"
#include "Theme.h"
#include "Widget.h"

namespace jrim {

class AboutLayer;
class HelpLayer;
class SlashMenuLayer;
class ThemePickerLayer;
enum class SlashKind : unsigned char;

// Clipboard image support for pasting screenshots into documents: the image is
// decoded from CF_DIB and encoded as PNG through WIC.
bool ClipboardHasImage();
bool SaveClipboardImageAsPng(const std::wstring& path);

class JmarkHost final {
public:
    struct AppState;

    struct Options {
        std::wstring title = L"Jmark";
        std::vector<std::pair<std::wstring, wui::RefPtr>> accelerators;
        // Accelerators that must be seen before the focused widget: the editor
        // would otherwise read Ctrl+Shift+V as Ctrl+V (paste).
        std::vector<std::wstring> priorityAccelerators;
        std::function<bool(float)> onFrame;
        std::function<bool()> onClosing;
        std::function<Theme()> theme;
        // Live theme swatch preview (in-memory only, never persisted) and commit
        // (persisted via settings) for the ThemePicker overlay.
        std::function<void(Theme)> onThemePreview;
        std::function<void(Theme)> onThemeCommit;
        std::function<void(const std::wstring&)> onDropFile;
        // Ctrl + wheel over the source / preview surface. `steps` is signed
        // wheel notches; the app maps it to AppState::ZoomFont.
        std::function<void(float)> onFontZoom;
    };

    static JmarkHost* Instance() { return instance_; }

    JmarkHost();
    ~JmarkHost();

    int Run(HINSTANCE instance, wui::WidgetPtr root, const Options& options);

    void ShowMenu(std::vector<wui::PopupMenuItem> items, wui::Point anchor);
    void CloseMenu();
    // Interactive swatch studio: hover previews the whole window, click commits.
    void ShowThemePicker(wui::Point anchor);
    void CloseThemePicker();
    bool IsThemePickerOpen() const;
    // Theme value safe to write into settings: while the picker is open, preview
    // changes are transient and only CommittedTheme() may be persisted.
    Theme PersistentTheme(Theme fallback) const;
    // Transient full-path label for a hovered tab. Painted after the tree but
    // never installed as the root overlay, so it cannot swallow clicks.
    void ShowToolTip(std::wstring text, wui::Point anchor);
    void HideToolTip();
    void ShowConfirm(const std::wstring& title, const std::wstring& message,
                     const std::vector<std::wstring>& buttons,
                     std::function<void(int)> onResult);
    // Modal About card: logo + "Jmark" + version + description.
    void ShowAbout(const std::wstring& version);
    // Modal reference cards (shortcuts / Markdown syntax) with mouse selection
    // and copy of the selected range.
    void ShowSyntaxHelp();
    void ShowShortcuts();

    // Non-modal slash command popup. Typing and IME composition stay in the
    // focused editor; the layer intercepts only Up/Down/Enter/Tab/Esc.
    void ShowSlashMenu(const std::wstring& query, const wui::CompositionCaret& caret,
                       std::function<void(SlashKind)> onSelect);
    void UpdateSlashMenu(const std::wstring& query, const wui::CompositionCaret& caret);
    // External close (never call from inside the layer's own callbacks).
    void CloseSlashMenu();
    bool IsSlashMenuOpen() const;
    // True when a different overlay (menu/dialog/help) currently owns the slot.
    bool HasOtherOverlay();

    void Minimize();
    void ToggleMaximize();
    void CloseWindow();
    void FocusWidget(wui::Widget* target);
    wui::Widget* FocusedWidget() const { return focused_.lock().get(); }

    // Window frame persistence: physical pixels, captured before the window dies.
    void SetInitialPlacement(int x, int y, int w, int h, bool maximized);
    void GetWindowFrame(int& x, int& y, int& w, int& h, bool& maximized) const;

    HWND Window() const { return hwnd_; }
    float Scale() const { return scale_; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void Paint();
    void ApplyWindowCorners();
    void DispatchPointer(UINT msg, int x, int y);
    bool DispatchKey(int vk, int modifiers);
    void UpdateHover(int x, int y);
    void SetFocus(wui::Widget* target);
    void PrepareOverlay();
    wui::OverlayLayer* CurrentOverlay();
    // Detaches slash_ from root_ (if still attached) before releasing it.
    void ResetSlashMenu();
    wui::Widget* Hit(int x, int y) const;
    wui::Point Local(int x, int y) const { return {x / scale_, y / scale_}; }
    void EnsureTarget();
    void OnFrame(float dt);

    std::unique_ptr<AppState> app_;
    wui::WidgetPtr root_;
    Options options_;
    HWND hwnd_ = nullptr;
    float scale_ = 1.0f;
    int initX_ = 0, initY_ = 0, initW_ = 0, initH_ = 0;
    bool initMax_ = false;
    bool hasPlacement_ = false;
    std::unique_ptr<wui::OverlayLayer> menu_;
    // Theme swatch studio popup. Detached and released on the frame pump (never
    // from inside its own callbacks); its destructor restores uncommitted state.
    std::unique_ptr<ThemePickerLayer> themePicker_;
    // Modal confirmation card. It is the framework's dialog layer (wui::MakeDialogLayer),
    // not a Jmark-drawn overlay: the card, its button row and the Escape→cancel rule
    // are the same widgets every other Werfs consumer gets.
    std::unique_ptr<wui::OverlayLayer> confirm_;
    // About card. Unlike the confirm prompt this one is Jmark-drawn: the card is
    // built around the app logo, which the framework dialog cannot show.
    std::unique_ptr<AboutLayer> about_;
    // Background apps.json check for the About card. The worker thread owns a
    // shared probe; OnFrame polls its completion flag and feeds the result to
    // about_. Reopening the card replaces the probe so stale results are dropped.
    struct AboutProbe;
    std::shared_ptr<AboutProbe> aboutProbe_;
    // Help reference card (shortcuts or Markdown syntax).
    std::unique_ptr<HelpLayer> help_;
    // Non-modal slash command popup. Detached from root_ as soon as it goes
    // inactive; the unique_ptr is released in OnFrame/CurrentOverlay outside
    // the layer's own call stack.
    std::unique_ptr<SlashMenuLayer> slash_;
    // Hover tooltip. Pending state carries the hover until the short delay has
    // elapsed; the live layer is painted directly and owns no input.
    std::unique_ptr<wui::OverlayLayer> tooltip_;
    std::wstring pendingTipText_;
    wui::Point pendingTipAnchor_{};
    bool tipPending_ = false;
    std::chrono::steady_clock::time_point tipDeadline_{};
    std::weak_ptr<wui::Widget> hovered_;
    std::weak_ptr<wui::Widget> pressed_;
    std::weak_ptr<wui::Widget> focused_;
    bool tracking_ = false;
    bool composition_ = false;
    // Set when a WM_KEYDOWN was consumed by a shortcut/widget and Windows will
    // still translate it into a WM_CHAR (Ctrl+K then V). The paired WM_CHAR is
    // dropped so the chord's second key cannot type into the focused editor.
    bool suppressChar_ = false;

    static JmarkHost* instance_;
};

} // namespace jrim
