// SPDX-License-Identifier: MIT
// Jmark — native Markdown editor on the Werfs framework.
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
#undef DrawText

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "Core.h"
#include "Demo.h"
#include "DocxExport.h"
#include "FileAssoc.h"
#include "FolderOps.h"
#include "Persist.h"
#include "FileDialog.h"
#include "JmarkHost.h"
#include "Mvvm.h"
#include "PdfExport.h"
#include "SlashMenu.h"
#include "Table.h"
#include "Theme.h"
#include "Widgets.h"

namespace {

// The version lives in CMakeLists.txt (project VERSION) and reaches the exe's
// VERSIONINFO from there; keep this in step with it so 关于 and 文件属性 agree.
constexpr wchar_t kAppVersion[] = L"2.4.15.0";

// Streaming parse budget: the millisecond limit is what bounds a frame; the
// line cap is only a safety net so a fast machine is not held to 2000 lines
// per tick (which would stretch a 100 MB file to many seconds of catch-up).
constexpr size_t kParseFrameLines = size_t{1} << 20;

// Name of the built-in example document. Edits to it are auto-saved next to
// the executable under this name, so they survive without touching draft.json.
constexpr wchar_t kDemoFileName[] = L"Jmark 使用示例.md";

std::wstring ExeDir() {
    wchar_t module[MAX_PATH]{};
    GetModuleFileNameW(nullptr, module, MAX_PATH);
    return std::filesystem::path(module).parent_path().wstring();
}

std::wstring StartupPath() {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring path;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (argv[i][0] != L'-' && argv[i][0] != L'/') { path = argv[i]; break; }
        }
        LocalFree(argv);
    }
    return path;
}

size_t TableCellOffset(const std::string& text, size_t line, size_t col) {
    size_t start = 0;
    for (size_t i = 0; i < line; ++i) {
        const size_t nl = text.find('\n', start);
        if (nl == std::string::npos) return text.size();
        start = nl + 1;
    }
    size_t pipes = 0;
    for (size_t p = start; p < text.size() && text[p] != '\n'; ++p) {
        if (text[p] != '|') continue;
        if (++pipes == col + 1) {
            ++p;
            while (p < text.size() && text[p] == ' ') ++p;
            return p;
        }
    }
    return std::min(text.size(), start);
}

// COM per dialog call; RPC_E_CHANGED_MODE still gives a usable apartment.
class ComScope {
public:
    ComScope() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        initialized_ = hr == S_OK;
        usable_ = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
    }
    ~ComScope() {
        if (initialized_) CoUninitialize();
    }
    bool Usable() const { return usable_; }

private:
    bool initialized_ = false;
    bool usable_ = false;
};

// The framework's ShowSave creates CLSID_FileSaveDialog but queries it for
// IFileOpenDialog, so CoCreateInstance fails and Save As silently does nothing.
// Use the correct interface here; ShowOpen / folder picking are still delegated
// to the framework service.
wui::FileDialogResult ShowNativeSaveDialog(const wui::FileDialogRequest& request,
                                           HWND owner) {
    ComScope com;
    if (!com.Usable()) return {};
    Microsoft::WRL::ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.GetAddressOf())))) {
        return {};
    }
    if (!request.title.empty()) dialog->SetTitle(request.title.c_str());
    if (!request.defaultExtension.empty()) {
        dialog->SetDefaultExtension(request.defaultExtension.c_str());
    }
    if (!request.suggestedName.empty()) dialog->SetFileName(request.suggestedName.c_str());
    std::vector<COMDLG_FILTERSPEC> specs;
    specs.reserve(request.filters.size());
    for (const auto& filter : request.filters) {
        specs.push_back(COMDLG_FILTERSPEC{filter.label.c_str(), filter.pattern.c_str()});
    }
    if (!specs.empty()) {
        dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
        dialog->SetFileTypeIndex(1);
    }
    if (!request.initialPath.empty()) {
        Microsoft::WRL::ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(request.initialPath.c_str(), nullptr,
                                                  IID_PPV_ARGS(folder.GetAddressOf())))) {
            dialog->SetFolder(folder.Get());
        }
    }
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT |
                           FOS_PATHMUSTEXIST | FOS_NOREADONLYRETURN);
    }
    if (FAILED(dialog->Show(owner))) return {};
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(item.GetAddressOf()))) return {};
    PWSTR raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw))) return {};
    wui::FileDialogResult result;
    result.accepted = true;
    result.paths.emplace_back(raw);
    CoTaskMemFree(raw);
    return result;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    using namespace jrim;
    const auto started = std::chrono::steady_clock::now();
    auto state = std::make_shared<AppState>();

    std::vector<DocSnapshot> tabs;
    size_t activeTab = 0;
    // Tracks the active slash-menu trigger (`/` byte offset in the buffer).
    // After Esc / outside-click dismissal, `suppressed` prevents immediate
    // reopening until the caret leaves the trigger or the `/` is edited away.
    struct SlashSession {
        size_t slashPos = static_cast<size_t>(-1);
        bool suppressed = false;
    } slashSession;
    std::shared_ptr<TabBarWidget> tabBar;
    std::shared_ptr<SidebarWidget> sidebar;
    std::function<void(size_t)> switchTab;
    std::function<void()> newTab;
    std::function<void()> openFolder;
    std::function<void(const std::wstring&, Mode)> openPathInTabWithMode;
    std::function<void(const std::wstring&)> openPathInTab;
    std::function<void(const std::wstring&)> createNewDoc;
    std::function<void()> saveWorkspaceSettings;
    std::function<void()> syncTabs;

    const PersistSettings settings = LoadSettings();
    // A folder chosen in 文件 → 打开文件夹 stays the tree root until another
    // folder is chosen; otherwise the tree follows the active document.
    std::wstring chosenRoot = settings.sidebarRoot;
    state->theme = settings.theme;
    state->mode = settings.mode;
    state->splitRatio = settings.splitRatio;
    state->fontScale = std::clamp(settings.fontScale, AppState::kMinFontScale,
                                  AppState::kMaxFontScale);
    std::vector<RecentEntry> recent = LoadRecent();

    const std::wstring startup = StartupPath();
    DraftState draft;
    const bool hasDraft = LoadDraft(draft);
    if (!startup.empty()) {
        state->OpenFile(startup);
        PushRecent(recent, startup, state->fileName);
    } else if (hasDraft && !draft.content.empty() && draft.path.empty()) {
        state->filePath = draft.path;
        state->fileName = draft.name.empty() ? L"未命名.md" : draft.name;
        state->SetText(draft.content);
        state->dirty = draft.dirty;
        state->showWelcome = false;
    } else {
        state->showWelcome = true;
    }

    state->sidebarOpen = settings.sidebarOpen;
    state->sidebarPage = settings.sidebarPage;
    state->menuExpanded = settings.menuExpanded;
    state->statusMetricsLevel = settings.statusMetricsLevel;
    auto snapshotFromFile = [](const std::wstring& path) {
        AppState temp;
        if (!temp.OpenFile(path)) return DocSnapshot{};
        return temp.Capture();
    };
    // Every file remembers its own view mode. tabModes is aligned with
    // tabPaths; settings written before per-file modes existed fall back to
    // the old single session-wide mode.
    auto savedModeFor = [&](size_t index) -> Mode {
        return index < settings.tabModes.size() ? settings.tabModes[index] : settings.mode;
    };
    if (!startup.empty()) {
        // A path passed on the command line (or dragged onto the exe) must win
        // over the restored session. It is already loaded into `state`, so
        // keep that snapshot and never reopen the same file a second time.
        tabs.push_back(state->Capture());
        activeTab = 0;
        for (size_t i = 0; i < settings.tabPaths.size(); ++i) {
            const auto& path = settings.tabPaths[i];
            if (path == state->filePath) {
                // The startup file was saved with a mode of its own too.
                state->mode = savedModeFor(i);
                tabs[0].mode = state->mode;
                continue;
            }
            DocSnapshot snapshot = snapshotFromFile(path);
            if (!snapshot.filePath.empty()) {
                snapshot.mode = savedModeFor(i);
                tabs.push_back(std::move(snapshot));
            }
        }
        // No Restore(): that would read the startup file back in byte-for-byte
        // and rebuild its line index all over again.
    } else {
        for (size_t i = 0; i < settings.tabPaths.size(); ++i) {
            DocSnapshot snapshot = snapshotFromFile(settings.tabPaths[i]);
            if (!snapshot.filePath.empty()) {
                snapshot.mode = savedModeFor(i);
                tabs.push_back(std::move(snapshot));
            }
        }
        if (tabs.empty()) tabs.push_back(state->Capture());
        activeTab = std::min(settings.activeTab, tabs.size() - 1);
        if (!settings.tabPaths.empty()) state->Restore(tabs[activeTab]);
    }
    // Restoring the active tab already set its view mode; never overwrite it
    // with a session-wide value. The split position is still session-wide.
    state->splitRatio = settings.splitRatio;

    auto dialogs = std::unique_ptr<wui::IFileDialogService>(wui::CreateWin32FileDialogService());
    wui::SetFileDialogService(dialogs.get());

    auto host = std::make_unique<JmarkHost>();
    host->SetInitialPlacement(settings.winX, settings.winY, settings.winW, settings.winH,
                              settings.maximized);
    saveWorkspaceSettings = [&]() {
        PersistSettings out;
        // While the theme swatch studio is previewing, never persist a transient
        // hover preview -- only the last committed theme belongs on disk.
        out.theme = host->PersistentTheme(state->theme);
        out.mode = state->mode;
        out.splitRatio = state->splitRatio;
        out.fontScale = state->fontScale;
        out.activeTab = activeTab;
        out.sidebarOpen = state->sidebarOpen;
        out.sidebarPage = state->sidebarPage;
        out.sidebarRoot = chosenRoot;
        out.menuExpanded = state->menuExpanded;
        out.statusMetricsLevel = state->statusMetricsLevel;
        for (size_t i = 0; i < tabs.size(); ++i) {
            if (tabs[i].filePath.empty()) continue;
            out.tabPaths.push_back(tabs[i].filePath);
            // The mode buttons update `state` without refreshing the active
            // snapshot, so read the active tab's mode from there.
            out.tabModes.push_back(i == activeTab ? state->mode : tabs[i].mode);
        }
        if (host->Window()) {
            host->GetWindowFrame(out.winX, out.winY, out.winW, out.winH, out.maximized);
        }
        SaveSettings(out);
    };
    std::shared_ptr<SourceEditorWidget> source;
    std::vector<wui::RefPtr> commands;
    auto command = [&](std::function<void()> fn) -> wui::RefPtr {
        auto c = std::make_shared<wui::RelayCommand>(std::move(fn));
        commands.push_back(std::static_pointer_cast<wui::RefObject>(c));
        return commands.back();
    };

    auto openFile = [&]() {
        wui::FileDialogRequest req;
        req.title = L"打开 Markdown 文档";
        req.filters = {{L"Markdown 文件", L"*.md;*.markdown;*.txt"}, {L"所有文件", L"*.*"}};
        const auto result = dialogs->ShowOpen(req);
        if (result.accepted && !result.paths.empty()) {
            if (openPathInTab) openPathInTab(result.paths.front());
        }
    };
    auto saveFile = [&](bool as) {
        if (as || state->filePath.empty()) {
            wui::FileDialogRequest req;
            req.title = L"保存 Markdown 文档";
            req.defaultExtension = L"md";
            req.suggestedName = state->fileName;
            req.filters = {{L"Markdown 文件", L"*.md"}, {L"所有文件", L"*.*"}};
            if (!state->filePath.empty()) {
                req.initialPath = std::filesystem::path(state->filePath).parent_path().wstring();
            }
            const auto result = ShowNativeSaveDialog(req, host->Window());
            if (!result.accepted || result.paths.empty()) return;
            if (!state->SaveFile(result.paths.front())) return;
            PushRecent(recent, state->filePath, state->fileName);
            SaveRecent(recent);
            ClearDraft();
        } else {
            if (!state->SaveFile(state->filePath)) return;
            SaveRecent(recent);
            ClearDraft();
        }
        if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
        if (syncTabs) syncTabs();
        if (saveWorkspaceSettings) saveWorkspaceSettings();
    };

    auto run = [&](Command cmd) {
        switch (cmd) {
            case Command::New:
                if (newTab) newTab();
                else {
                    state->filePath.clear();
                    state->fileName = L"未命名.md";
                    state->SetText("");
                    state->showWelcome = false;
                    state->dirty = false;
                    ClearDraft();
                    state->OnCommand(Command::ModePreview);
                }
                break;
            case Command::Open: openFile(); break;
            case Command::OpenFolder:
                if (openFolder) openFolder();
                break;
            case Command::Save: saveFile(false); break;
            case Command::SaveAs: saveFile(true); break;
            case Command::Exit: host->CloseWindow(); break;
            case Command::ModeSource:
            case Command::ModeSplit:
            case Command::ModePreview:
                state->mode = static_cast<Mode>(static_cast<int>(cmd) -
                    static_cast<int>(Command::ModeSource));
                state->showWelcome = false;
                if (saveWorkspaceSettings) saveWorkspaceSettings();
                break;
            case Command::Theme:
                state->theme = CycleTheme(state->theme);
                if (saveWorkspaceSettings) saveWorkspaceSettings();
                break;
            case Command::Help:
                host->ShowShortcuts();
                break;
            case Command::ExportPdf: {
                wui::FileDialogRequest req;
                req.title = L"导出为 PDF（耀金配色）";
                req.defaultExtension = L"pdf";
                std::wstring baseName = state->fileName.empty() ? L"未命名" : state->fileName;
                const size_t dot = baseName.find_last_of(L'.');
                if (dot != std::wstring::npos && dot > 0) baseName.resize(dot);
                req.suggestedName = baseName + L".pdf";
                req.filters = {{L"PDF 文件 (*.pdf)", L"*.pdf"}};
                if (!state->filePath.empty()) {
                    req.initialPath =
                        std::filesystem::path(state->filePath).parent_path().wstring();
                }
                const auto picked = ShowNativeSaveDialog(req, host->Window());
                if (!picked.accepted || picked.paths.empty()) break;

                HCURSOR prevCursor = SetCursor(LoadCursor(nullptr, IDC_WAIT));
                std::wstring error;
                const bool exported =
                    ExportPdfFile(state, picked.paths.front(), {}, &error);
                SetCursor(prevCursor);

                HWND hwnd = host->Window();
                if (exported) {
                    MessageBoxW(hwnd,
                                (L"已导出白底耀金配色 PDF：\n" + picked.paths.front()).c_str(),
                                L"导出 PDF", MB_OK | MB_ICONINFORMATION);
                } else {
                    const std::wstring msg =
                        error.empty() ? L"导出 PDF 失败，请检查输出路径和 Microsoft Print to PDF 是否可用。"
                                      : error;
                    MessageBoxW(hwnd, msg.c_str(), L"导出 PDF 失败", MB_OK | MB_ICONWARNING);
                }
                break;
            }
            case Command::ExportDocx: {
                wui::FileDialogRequest req;
                req.title = L"导出为 Word 文档";
                req.defaultExtension = L"docx";
                std::wstring baseName = state->fileName.empty() ? L"未命名" : state->fileName;
                const size_t dot = baseName.find_last_of(L'.');
                if (dot != std::wstring::npos && dot > 0) baseName.resize(dot);
                req.suggestedName = baseName + L".docx";
                req.filters = {{L"Word 文档 (*.docx)", L"*.docx"}};
                if (!state->filePath.empty()) {
                    req.initialPath =
                        std::filesystem::path(state->filePath).parent_path().wstring();
                }
                const auto picked = ShowNativeSaveDialog(req, host->Window());
                if (!picked.accepted || picked.paths.empty()) break;

                HCURSOR prevCursor = SetCursor(LoadCursor(nullptr, IDC_WAIT));
                std::wstring error;
                const bool exported =
                    ExportDocxFile(state, picked.paths.front(), {}, &error);
                SetCursor(prevCursor);

                HWND hwnd = host->Window();
                if (exported) {
                    MessageBoxW(hwnd,
                                (L"已导出可编辑的 Word 文档（公式可直接编辑、Mermaid 为矢量 SVG）：\n" +
                                 picked.paths.front()).c_str(),
                                L"导出 Word", MB_OK | MB_ICONINFORMATION);
                } else {
                    const std::wstring msg =
                        error.empty() ? L"导出 Word 失败，请检查输出路径。"
                                      : error;
                    MessageBoxW(hwnd, msg.c_str(), L"导出 Word 失败", MB_OK | MB_ICONWARNING);
                }
                break;
            }
        }
        if (auto* root = host->Window()) InvalidateRect(root, nullptr, FALSE);
    };
    state->OnCommand = run;

    auto title = std::make_shared<TitleBarWidget>(state);
    auto tools = std::make_shared<ToolBarWidget>(state);
    source = std::make_shared<SourceEditorWidget>(state);
    auto preview = std::make_shared<PreviewWidget>(state);
    auto splitter = std::make_shared<SplitterWidget>(state);
    auto status = std::make_shared<StatusBarWidget>(state);
    status->OnMenuToggle = [&]() {
        if (saveWorkspaceSettings) saveWorkspaceSettings();
    };
    status->OnStatusToggle = [&]() {
        if (saveWorkspaceSettings) saveWorkspaceSettings();
    };
    auto findBar = std::make_shared<FindBarWidget>(state);
    const auto revealFindLine = [source, preview, state, hostPtr = host.get()](size_t line) {
        // Moving between hits changes the caret (status bar line/column) and has
        // to bring the target line on screen in both the source editor and the
        // rendered preview; only updating state left the viewport behind.
        source->RevealCaret();
        if (state->mode != Mode::Source) preview->RevealLine(line);
        source->Invalidate(wui::AffectsRender);
        preview->Invalidate(wui::AffectsRender);
        if (hostPtr && hostPtr->Window()) InvalidateRect(hostPtr->Window(), nullptr, FALSE);
    };
    findBar->OnRevealLine = revealFindLine;
    auto welcome = std::make_shared<WelcomeWidget>(state);
    tabBar = std::make_shared<TabBarWidget>(state);
    sidebar = std::make_shared<SidebarWidget>(state);
    auto root = std::make_shared<RootWidget>(state, title, tools, source, preview, splitter,
                                             status, findBar, welcome, tabBar, sidebar);

    auto setSidebarRootFromState = [&]() {
        std::wstring dir;
        if (!chosenRoot.empty()) {
            dir = chosenRoot;
        } else if (!state->filePath.empty()) {
            dir = std::filesystem::path(state->filePath).parent_path().wstring();
        } else {
            std::error_code ec;
            dir = std::filesystem::current_path(ec).wstring();
            if (ec) dir.clear();
        }
        sidebar->SetRoot(dir);
    };

    openFolder = [&]() {
        wui::FileDialogRequest req;
        req.title = L"选择目录树根目录";
        req.pickFolders = true;
        req.initialPath = chosenRoot.empty() ? sidebar->Root() : chosenRoot;
        const auto result = dialogs->ShowOpen(req);
        if (!result.accepted || result.paths.empty()) return;
        const std::wstring& dir = result.paths.front();
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec) || ec) return;
        chosenRoot = dir;
        sidebar->SetRoot(chosenRoot);
        state->sidebarOpen = true;
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };

    syncTabs = [&]() {
        std::vector<TabBarWidget::Tab> list;
        for (const auto& tab : tabs) {
            list.push_back({tab.fileName.empty() ? L"未命名.md" : tab.fileName,
                            tab.dirty, tab.filePath});
        }
        tabBar->SetTabs(std::move(list), activeTab);
    };

    // Tab labels show only the file name; menus and tooltips need the full path.
    auto absolutePathOf = [](const std::wstring& path) {
        if (path.empty()) return std::wstring();
        std::error_code ec;
        const auto absolute = std::filesystem::absolute(path, ec);
        return ec ? path : absolute.wstring();
    };

    unsigned long long savedRevision = state->doc.revision;
    unsigned long long seenRevision = state->doc.revision;
    auto lastEdit = std::chrono::steady_clock::now();

    auto writeSnapshot = [](const DocSnapshot& tab) -> bool {
        if (tab.filePath.empty()) return false;
        return WriteTextAtomic(tab.filePath, tab.text);
    };

    auto saveDraftNow = [&]() {
        if (state->showWelcome || state->buffer.Size() == 0) return;
        // Share the buffer chunks; the serializer escapes them straight to disk
        // instead of copying the whole document through DraftState/QuoteJson.
        const auto snapshot = state->buffer.Snapshot();
        if (!snapshot) return;
        SaveDraftSnapshot(state->filePath, state->fileName, *snapshot,
                          state->dirty, 0);
        savedRevision = state->doc.revision;
    };

    auto isDemoDoc = [](const AppState& s) {
        return s.filePath.empty() && s.fileName == kDemoFileName;
    };

    // The built-in example has no backing file. As soon as it is edited, save
    // the content next to the executable (not to draft.json) so edits are easy
    // to find and survive; writes happen on the same idle auto-save cadence as
    // file-backed tabs, not only on close.
    auto saveDemoNow = [&]() {
        if (state->showWelcome || state->buffer.Size() == 0) return;
        const std::wstring target = ExeDir() + L"\\" + std::wstring(kDemoFileName);
        if (!WriteTextAtomic(target, state->buffer.Snapshot())) return;
        state->dirty = false;
        if (activeTab < tabs.size()) {
            tabs[activeTab] = state->Capture();
            tabs[activeTab].dirty = false;
        }
        ClearDraft();
        syncTabs();
        savedRevision = state->doc.revision;
    };

    // Auto mode: file-backed tabs are written to disk after a short idle delay.
    // Untitled tabs keep only the local draft; no dialog interrupts editing or exit.
    auto autoSaveNow = [&]() {
        if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
        bool changed = false;
        for (auto& tab : tabs) {
            if (!tab.dirty || tab.filePath.empty()) continue;
            if (!writeSnapshot(tab)) continue;
            tab.dirty = false;
            changed = true;
        }
        if (activeTab < tabs.size()) state->dirty = tabs[activeTab].dirty;
        if (changed) syncTabs();
        if (state->dirty && !state->showWelcome && state->buffer.Size() != 0) {
            if (isDemoDoc(*state)) saveDemoNow();
            else saveDraftNow();
        } else if (!state->dirty && !state->showWelcome) {
            ClearDraft();
        }
        savedRevision = state->doc.revision;
    };

    switchTab = [&](size_t index) {
        if (tabs.empty()) return;
        index = std::min(index, tabs.size() - 1);
        if (index == activeTab) return;
        slashSession = {};
        if (host) host->CloseSlashMenu();
        if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
        activeTab = index;
        state->Restore(tabs[activeTab]);
        state->ParseBudget(kParseFrameLines, 4.0);
        setSidebarRootFromState();
        syncTabs();
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };

    newTab = [&]() {
        if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
        // A new document is a real file in the current document's directory, so
        // it shows up in the directory panel immediately.
        std::wstring dir;
        if (!state->filePath.empty()) {
            dir = std::filesystem::path(state->filePath).parent_path().wstring();
        } else {
            std::error_code ec;
            dir = std::filesystem::current_path(ec).wstring();
            if (ec) dir.clear();
        }
        createNewDoc(dir);
    };

    auto closeTab = [&](size_t index) {
        if (tabs.empty()) return;
        index = std::min(index, tabs.size() - 1);
        if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
        tabs.erase(tabs.begin() + static_cast<std::ptrdiff_t>(index));
        if (tabs.empty()) {
            DocSnapshot fresh;
            fresh.fileName = L"未命名.md";
            fresh.mode = Mode::Preview;
            tabs.push_back(fresh);
        }
        activeTab = std::min(index, tabs.size() - 1);
        state->Restore(tabs[activeTab]);
        state->ParseBudget(kParseFrameLines, 4.0);
        setSidebarRootFromState();
        syncTabs();
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };

    // Close without saving: undo every edit back to the last explicit save and
    // write that baseline over the file. Auto-save may already have put the
    // discarded edits on disk, so the current buffer / `dirty` is not enough.
    auto closeTabDiscard = [&](size_t index) {
        if (tabs.empty()) return;
        index = std::min(index, tabs.size() - 1);
        DocSnapshot& target = tabs[index];
        if (!target.filePath.empty()) {
            if (!target.baseline ||
                !WriteTextAtomic(target.filePath, target.baseline)) {
                MessageBoxW(host->Window(),
                            L"无法将文档恢复到上次保存的内容，标签页未关闭。",
                            L"关闭且不保存", MB_ICONERROR | MB_OK);
                return;
            }
        }
        if (activeTab < tabs.size() && activeTab != index) {
            tabs[activeTab] = state->Capture();
        }
        tabs.erase(tabs.begin() + static_cast<std::ptrdiff_t>(index));
        if (tabs.empty()) {
            DocSnapshot fresh;
            fresh.fileName = L"未命名.md";
            fresh.mode = Mode::Preview;
            tabs.push_back(fresh);
        }
        activeTab = std::min(index, tabs.size() - 1);
        state->Restore(tabs[activeTab]);
        // The single recovery draft belongs to the now-active tab; drop the
        // discarded one's content and preserve the neighbour's if it is dirty.
        if (state->dirty && !state->showWelcome && state->buffer.Size() != 0) {
            saveDraftNow();
        } else {
            ClearDraft();
        }
        savedRevision = state->doc.revision;
        seenRevision = state->doc.revision;
        state->ParseBudget(kParseFrameLines, 4.0);
        setSidebarRootFromState();
        syncTabs();
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };

    auto finishTabChange = [&]() {
        state->ParseBudget(kParseFrameLines, 4.0);
        setSidebarRootFromState();
        syncTabs();
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };
    auto closeOthers = [&](size_t keep) {
        if (keep >= tabs.size() || tabs.size() <= 1) return;
        if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
        const DocSnapshot kept = tabs[keep];
        tabs.assign(1, kept);
        activeTab = 0;
        state->Restore(kept);
        finishTabChange();
    };
    auto closeRight = [&](size_t index) {
        if (index + 1 >= tabs.size()) return;
        if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
        tabs.resize(index + 1);
        if (activeTab > index) {
            activeTab = index;
            state->Restore(tabs[index]);
        }
        finishTabChange();
    };
    auto closeAll = [&]() {
        if (tabs.empty()) return;
        // Keep the strip's one-tab minimum, but clear the document and return to
        // the welcome page so no closed file's text lingers in the editor.
        tabs.clear();
        DocSnapshot fresh;
        fresh.fileName = L"未命名.md";
        fresh.mode = Mode::Preview;
        tabs.push_back(fresh);
        activeTab = 0;
        state->Restore(fresh);
        state->showWelcome = true;
        finishTabChange();
    };

    openPathInTabWithMode = [&](const std::wstring& path, Mode defaultMode) {
        if (path.empty()) return;
        for (size_t i = 0; i < tabs.size(); ++i) {
            if (tabs[i].filePath == path) { switchTab(i); return; }
        }
        AppState temp;
        if (!temp.OpenFile(path)) return;
        DocSnapshot snapshot = temp.Capture();
        snapshot.mode = defaultMode;
        if (tabs.size() == 1 && tabs[0].filePath.empty() &&
            (!tabs[0].text || tabs[0].text->size == 0) && !tabs[0].dirty) {
            tabs[0] = snapshot;
            activeTab = 0;
        } else {
            if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
            tabs.push_back(snapshot);
            activeTab = tabs.size() - 1;
        }
        state->Restore(snapshot);
        state->ParseBudget(kParseFrameLines, 4.0);
        PushRecent(recent, state->filePath, state->fileName);
        SaveRecent(recent);
        setSidebarRootFromState();
        syncTabs();
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };
    openPathInTab = [&](const std::wstring& path) {
        // Newly opened documents default to the live/WYSIWYG preview view.
        openPathInTabWithMode(path, Mode::Preview);
    };

    auto openDemo = [&]() {
        // Always show the built-in example document, never a JmarkSample.md
        // lying next to the executable or in the current working directory.
        state->filePath.clear();
        state->fileName = kDemoFileName;
        state->SetText(DemoMarkdown());
        state->showWelcome = false;
        state->mode = Mode::Preview;
        if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
        setSidebarRootFromState();
        syncTabs();
        if (saveWorkspaceSettings) saveWorkspaceSettings();
    };
    auto toWelcomeRecent = [](const std::vector<RecentEntry>& entries) {
        std::vector<WelcomeRecent> out;
        for (const auto& entry : entries) out.push_back({entry.name, entry.path});
        return out;
    };
    welcome->SetRecent(toWelcomeRecent(recent));
    welcome->OnNew = [run]() { run(Command::New); };
    welcome->OnOpen = [run]() { run(Command::Open); };
    welcome->OnDemo = [&]() { openDemo(); };
    welcome->OnRecent = [&](const std::wstring& path) {
        openPathInTab(path);
        welcome->SetRecent(toWelcomeRecent(recent));
    };

    title->SetWindowButtonHandler([&](int which) {
        if (which < 0) host->Minimize();
        else if (which == 0) host->ToggleMaximize();
        else host->CloseWindow();
    });
    title->SetModeButtonHandler([&]() {
        // Cycle through the three views: source -> preview -> split -> source.
        run(state->mode == Mode::Source  ? Command::ModePreview
            : state->mode == Mode::Preview ? Command::ModeSplit
                                           : Command::ModeSource);
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    });

    auto menuItem = [&](const wchar_t* text, const wchar_t* hint, Command cmd) {
        wui::PopupMenuItem item;
        item.kind = wui::PopupMenuItem::Kind::Command;
        item.text = text;
        if (hint) item.hint = hint;
        item.command = command([run, cmd]() { run(cmd); });
        return item;
    };
    auto separator = []() {
        wui::PopupMenuItem item;
        item.kind = wui::PopupMenuItem::Kind::Separator;
        return item;
    };
    auto header = [](const wchar_t* text) {
        wui::PopupMenuItem item;
        item.kind = wui::PopupMenuItem::Kind::Header;
        item.text = text;
        return item;
    };

    std::function<void()> openFind;
    auto showMenu = [&](int id, wui::Point anchor) {
        std::vector<wui::PopupMenuItem> items;
        switch (id) {
            case 0: { // 文件
                // 文件关联菜单暂时隐藏：Windows 8+ 不允许程序直接改默认程序，
                // 只能经由系统“默认应用”设置页让用户确认一次。
                items = {menuItem(L"新建", L"Ctrl+N", Command::New),
                         menuItem(L"打开…", L"Ctrl+O", Command::Open),
                         menuItem(L"打开文件夹…", nullptr, Command::OpenFolder),
                         separator(),
                         menuItem(L"保存", L"Ctrl+S", Command::Save),
                         menuItem(L"另存为…", L"Ctrl+Shift+S", Command::SaveAs),
                         separator(),
                         menuItem(L"导出为 PDF…", L"Ctrl+P", Command::ExportPdf),
                         menuItem(L"导出为 Word…", nullptr, Command::ExportDocx),
                         separator(),
                         menuItem(L"退出", nullptr, Command::Exit)};
                break;
            }
            case 1: { // 编辑
                wui::PopupMenuItem undoItem;
                undoItem.text = L"撤销"; undoItem.hint = L"Ctrl+Z";
                undoItem.command = command([state]() { state->Undo(); });
                wui::PopupMenuItem redoItem;
                redoItem.text = L"重做"; redoItem.hint = L"Ctrl+Y";
                redoItem.command = command([state]() { state->Redo(); });
                wui::PopupMenuItem findItem;
                findItem.text = L"查找替换"; findItem.hint = L"Ctrl+F";
                findItem.command = command(openFind);
                items = {undoItem, redoItem, separator(), findItem};
                break;
            }
            case 2: { // 视图：模式切换 + 主题色卡（悬停实时预览、点击确定）
                wui::PopupMenuItem picker;
                picker.kind = wui::PopupMenuItem::Kind::Command;
                picker.text = L"主题色卡";
                picker.hint = ThemeName(state->theme);
                picker.invoke = [hostPtr = host.get(), anchor]() {
                    hostPtr->ShowThemePicker(anchor);
                };
                items = {menuItem(L"源码模式", nullptr, Command::ModeSource),
                         menuItem(L"分屏模式", nullptr, Command::ModeSplit),
                         menuItem(L"即时模式", nullptr, Command::ModePreview),
                         separator(),
                         header(L"颜色主题"),
                         picker};
                break;
            }
            case 3: { // 帮助
                wui::PopupMenuItem syntax;
                syntax.text = L"Markdown 输入语法";
                syntax.command = command([&host]() { host->ShowSyntaxHelp(); });
                wui::PopupMenuItem about;
                about.text = L"关于 Jmark";
                about.command = command([&host]() { host->ShowAbout(kAppVersion); });
                items = {menuItem(L"快捷键与帮助", nullptr, Command::Help), syntax, about};
                break;
            }
            default: return;
        }
        host->ShowMenu(std::move(items), anchor);
    };
    title->OnMenu = showMenu;
    tools->OnMenu = showMenu;
    status->OnMenu = showMenu;

    auto toggleSidebar = [&]() {
        state->sidebarOpen = !state->sidebarOpen;
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };
    tabBar->OnSidebarToggle = toggleSidebar;
    sidebar->OnSidebarToggle = toggleSidebar;
    tabBar->OnTabSelected = switchTab;
    tabBar->OnTabClosed = closeTab;
    tabBar->OnNewTab = [&]() { if (newTab) newTab(); };
    tabBar->OnTabContextMenu = [&](int index, wui::Point anchor) {
        if (index < 0 || static_cast<size_t>(index) >= tabs.size()) return;
        const std::wstring fullPath =
            absolutePathOf(tabs[static_cast<size_t>(index)].filePath);
        std::vector<wui::PopupMenuItem> items;
        auto add = [&](const wchar_t* text, std::function<void()> fn, bool enabled = true) {
            wui::PopupMenuItem item;
            item.text = text;
            item.enabled = enabled;
            item.command = command(std::move(fn));
            items.push_back(item);
        };
        add(L"关闭其他", [&, index]() { closeOthers(static_cast<size_t>(index)); },
            tabs.size() > 1);
        add(L"关闭且不保存", [&, index]() { closeTabDiscard(static_cast<size_t>(index)); });
        add(L"关闭右侧", [&, index]() { closeRight(static_cast<size_t>(index)); },
            static_cast<size_t>(index) + 1 < tabs.size());
        add(L"关闭全部", [&]() { closeAll(); });
        items.push_back(separator());
        add(L"复制地址", [fullPath]() {
            if (auto* cb = wui::ClipboardSystem::Get()) cb->SetText(fullPath);
        }, !fullPath.empty());
        add(L"打开所在目录", [fullPath]() {
            namespace fs = std::filesystem;
            const std::wstring dir = fs::path(fullPath).parent_path().wstring();
            if (dir.empty()) return;
            ShellExecuteW(nullptr, L"explore", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }, !fullPath.empty());
        host->ShowMenu(std::move(items), anchor);
    };
    tabBar->OnTabHover = [&](int index, wui::Point anchor) {
        if (index < 0 || static_cast<size_t>(index) >= tabs.size()) {
            host->HideToolTip();
            return;
        }
        const std::wstring fullPath =
            absolutePathOf(tabs[static_cast<size_t>(index)].filePath);
        if (fullPath.empty()) host->HideToolTip();
        else host->ShowToolTip(fullPath, anchor);
    };

    createNewDoc = [&](const std::wstring& dir) {
        if (dir.empty()) return;
        namespace fs = std::filesystem;
        std::wstring name = L"新文档.md";
        int suffix = 2;
        while (fs::exists(fs::path(dir) / name)) {
            name = L"新文档 " + std::to_wstring(suffix++) + L".md";
        }
        const fs::path path = fs::path(dir) / name;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out.close();
        // The tree caches its listing; refresh so the new file shows up at once.
        sidebar->Refresh();
        openPathInTabWithMode(path.wstring(), Mode::Preview);
    };
    sidebar->SetRoot(std::filesystem::current_path().wstring());
    setSidebarRootFromState();
    syncTabs();
    sidebar->OnOpenFile = openPathInTab;
    sidebar->OnNewDoc = createNewDoc;
    sidebar->OnOutlineJump = [&](size_t line) {
        // The outline hands over a line number, but the caret is a byte offset:
        // assigning the number directly dropped the caret a few lines into the
        // document instead of on the heading.
        const size_t target = std::min(line, state->buffer.LineCount() - 1);
        state->caret = state->buffer.LineStart(target);
        state->selAnchor = static_cast<size_t>(-1);
        source->RevealCaret();
        // The page has to follow the outline too: in split and preview modes the
        // heading is what the reader is looking at, not the source line.
        if (state->mode != Mode::Source) preview->RevealLine(target);
        host->FocusWidget(source.get());
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };
    auto beginInlineRename = [&](const std::wstring& path) {
        sidebar->BeginRename(path);
        host->FocusWidget(sidebar.get());
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };
    auto beginInlineCreateFolder = [&](const std::wstring& parent) {
        sidebar->BeginCreateFolder(parent);
        host->FocusWidget(sidebar.get());
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };
    // Central handler for both in-place rename and in-place new-folder creation.
    // `path` is the item's full path when renaming, or the parent dir when creating;
    // `oldName` is empty for creation. Returns false to keep the editor open.
    sidebar->OnInlineCommit = [&](const std::wstring& path, const std::wstring& oldName,
                                  const std::wstring& rawName, bool isDir) -> bool {
        namespace fs = std::filesystem;
        (void)isDir;
        const std::wstring name = folderops::TrimSlashes(rawName);
        if (!folderops::IsValidEntryName(name)) {
            MessageBoxW(host->Window(),
                        L"名称不合法，不能包含 \\ / : * ? \" < > | 等字符。",
                        L"重命名", MB_OK | MB_ICONWARNING);
            return false;
        }
        const bool creating = oldName.empty();
        std::error_code ec;
        const fs::path from = creating ? fs::path(path) / name : fs::path(path);
        const fs::path to = creating ? from : from.parent_path() / name;
        const std::wstring fromStr = from.wstring();
        const std::wstring toStr = to.wstring();
        if (!creating && folderops::EqualsPath(toStr, fromStr)) return true;
        if (fs::exists(to, ec)) {
            MessageBoxW(host->Window(), L"同名文件或目录已存在。",
                        creating ? L"新建目录" : L"重命名", MB_OK | MB_ICONWARNING);
            return false;
        }
        if (creating) {
            if (!fs::create_directory(to, ec) || ec) {
                MessageBoxW(host->Window(), L"无法创建目录。",
                            L"新建目录", MB_OK | MB_ICONWARNING);
                return false;
            }
        } else {
            fs::rename(from, to, ec);
            if (ec) {
                MessageBoxW(host->Window(), L"重命名失败，请确认文件未被占用。",
                            L"重命名", MB_OK | MB_ICONWARNING);
                return false;
            }
            if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
            for (auto& tab : tabs) {
                if (!folderops::IsPathAtOrWithin(tab.filePath, fromStr)) continue;
                tab.filePath = folderops::RebaseWithin(tab.filePath, fromStr, toStr);
                tab.fileName = fs::path(tab.filePath).filename().wstring();
            }
            if (folderops::IsPathAtOrWithin(state->filePath, fromStr)) {
                state->filePath = folderops::RebaseWithin(state->filePath, fromStr, toStr);
                state->fileName = fs::path(state->filePath).filename().wstring();
            }
            if (folderops::IsPathAtOrWithin(chosenRoot, fromStr)) {
                chosenRoot = folderops::RebaseWithin(chosenRoot, fromStr, toStr);
            }
        }
        sidebar->Refresh();
        if (!creating) syncTabs();
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
        return true;
    };
    sidebar->OnItemHover = [&](int index, wui::Point anchor) {
        if (index < 0) { host->HideToolTip(); return; }
        const std::wstring path = sidebar->ItemPath(static_cast<size_t>(index));
        if (path.empty()) host->HideToolTip();
        else host->ShowToolTip(path, anchor);
    };
    sidebar->OnFolderContextMenu = [&](wui::Point anchor) {
        const std::wstring root = sidebar->Root();
        std::vector<wui::PopupMenuItem> items;
        wui::PopupMenuItem openFolderItem;
        openFolderItem.text = L"打开文件夹…";
        openFolderItem.command = command([run]() { run(Command::OpenFolder); });
        items.push_back(openFolderItem);
        wui::PopupMenuItem newFolderItem;
        newFolderItem.text = L"新建目录…";
        newFolderItem.command = command([&, root]() { beginInlineCreateFolder(root); });
        items.push_back(newFolderItem);
        items.push_back(separator());
        wui::PopupMenuItem explorerItem;
        explorerItem.text = L"在资源管理器中打开";
        explorerItem.enabled = !root.empty();
        explorerItem.command = command([root]() {
            if (!root.empty()) ShellExecuteW(nullptr, L"explore", root.c_str(),
                                             nullptr, nullptr, SW_SHOWNORMAL);
        });
        items.push_back(explorerItem);
        wui::PopupMenuItem copyPathItem;
        copyPathItem.text = L"复制路径";
        copyPathItem.enabled = !root.empty();
        copyPathItem.command = command([root]() {
            if (auto* cb = wui::ClipboardSystem::Get()) cb->SetText(root);
        });
        items.push_back(copyPathItem);
        host->ShowMenu(std::move(items), anchor);
    };
    auto makeRenameItem = [&](const std::wstring& path) {
        wui::PopupMenuItem item;
        item.text = L"重命名…";
        item.command = command([&, path]() { beginInlineRename(path); });
        return item;
    };
    auto makeDeleteItem = [&](const std::wstring& path, bool isDir) {
        namespace fs = std::filesystem;
        wui::PopupMenuItem item;
        item.text = L"删除";
        item.command = command([&, path, isDir]() {
            const std::wstring name = fs::path(path).filename().wstring();
            const std::wstring title = isDir ? L"删除目录" : L"删除文档";
            const std::wstring msg = isDir
                ? (L"确定删除目录「" + name + L"」及其中的所有文档吗？")
                : L"确定删除这个文件吗？";
            host->ShowConfirm(title, msg, {L"删除", L"取消"},
                [&, path, isDir, title](int result) {
                    if (result != 0) return;
                    std::error_code removeEc;
                    if (isDir) fs::remove_all(path, removeEc);
                    else fs::remove(path, removeEc);
                    if (removeEc) {
                        MessageBoxW(host->Window(), L"删除失败，请确认文件未被占用。",
                                    title.c_str(), MB_OK | MB_ICONWARNING);
                        return;
                    }
                    if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
                    std::vector<DocSnapshot> kept;
                    for (auto& tab : tabs) {
                        if (!folderops::IsPathAtOrWithin(tab.filePath, path)) kept.push_back(tab);
                    }
                    if (kept.empty()) {
                        DocSnapshot fresh;
                        fresh.fileName = L"未命名.md";
                        fresh.mode = Mode::Preview;
                        kept.push_back(fresh);
                    }
                    tabs = std::move(kept);
                    activeTab = std::min(activeTab, tabs.size() - 1);
                    state->Restore(tabs[activeTab]);
                    setSidebarRootFromState();
                    sidebar->Refresh();
                    syncTabs();
                    if (saveWorkspaceSettings) saveWorkspaceSettings();
                    if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
                });
        });
        return item;
    };
    sidebar->OnContextMenuRequest = [&](const std::wstring& path, wui::Point anchor) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const bool isDir = fs::is_directory(path, ec);
        std::vector<wui::PopupMenuItem> items;
        wui::PopupMenuItem openItem;
        openItem.text = L"打开";
        openItem.command = command([&, path]() { openPathInTab(path); });
        items.push_back(openItem);
        if (isDir) {
            wui::PopupMenuItem newItem;
            newItem.text = L"在此新建文档";
            newItem.command = command([&, path]() { createNewDoc(path); });
            items.push_back(newItem);
            wui::PopupMenuItem newFolderItem;
            newFolderItem.text = L"在此新建目录…";
            newFolderItem.command = command([&, path]() { beginInlineCreateFolder(path); });
            items.push_back(newFolderItem);
        }
        items.push_back(separator());
        items.push_back(makeRenameItem(path));
        items.push_back(makeDeleteItem(path, isDir));
        host->ShowMenu(std::move(items), anchor);
    };

    // --- table editing helpers -------------------------------------------------
    // The preview (instant mode and split preview) exposes table cell selection
    // and a PingCode-style table context menu. These helpers parse the table
    // block, mutate the pure TableData and write the serialised Markdown back in
    // one edit, keeping the caret and the selected cell range in step.
    auto loadTableAt = [&](size_t blockIndex, jrim::TableData& table) -> bool {
        if (blockIndex >= state->doc.blocks.size()) return false;
        const jrim::Block block = state->doc.blocks[blockIndex];
        if (block.kind != jrim::BlockKind::Table || block.end <= block.start) return false;
        table = jrim::ParseTable(state->buffer.Slice(block.start, block.end - block.start));
        return !table.header.empty();
    };
    auto setTableSelection = [&](size_t blockIndex, const jrim::TableCellRange& range) {
        state->tableSelActive = true;
        state->tableTextSel = false;
        state->tableSelBlock = blockIndex;
        state->tableSelRow0 = range.row0;
        state->tableSelCol0 = range.col0;
        state->tableSelRow1 = range.row1;
        state->tableSelCol1 = range.col1;
        state->tableRow = range.row0;
        state->tableCol = range.col0;
    };
    auto commitTable = [&](size_t blockIndex, const jrim::TableData& table,
                           const jrim::TableCellRange& sel) {
        if (blockIndex >= state->doc.blocks.size()) return;
        const jrim::Block block = state->doc.blocks[blockIndex];
        if (block.kind != jrim::BlockKind::Table || block.end <= block.start) return;
        jrim::TableCellRange range = sel;
        range.Normalize();
        const std::string serialized = jrim::SerializeTable(table);
        // Visual row 0 is the header (line 0), visual row N is line N+1
        // (line 1 is the | --- | delimiter).
        const size_t line = range.row0 == 0 ? 0 : range.row0 + 1;
        const size_t cell = TableCellOffset(serialized, line, range.col0);
        state->EditAt(block.start, block.end - block.start, serialized);
        state->caret = block.start + cell;
        state->selAnchor = static_cast<size_t>(-1);
        state->ParseBudget(kParseFrameLines, 4.0);
        setTableSelection(blockIndex, range);
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };
    auto currentTableSelection = [&](jrim::TableData& table,
                                     jrim::TableCellRange& range) -> bool {
        if (!state->tableSelActive) return false;
        if (state->mode != Mode::Preview && state->mode != Mode::Split) return false;
        if (!loadTableAt(state->tableSelBlock, table)) return false;
        range.row0 = state->tableSelRow0;
        range.col0 = state->tableSelCol0;
        range.row1 = state->tableSelRow1;
        range.col1 = state->tableSelCol1;
        range.Normalize();
        range.row0 = std::min(range.row0, table.rows.size());
        range.row1 = std::min(range.row1, table.rows.size());
        range.col0 = std::min(range.col0, table.header.size() - 1);
        range.col1 = std::min(range.col1, table.header.size() - 1);
        return range.row0 <= range.row1 && range.col0 <= range.col1;
    };

    auto copySelection = [&](bool cut) {
        {
            jrim::TableData table;
            jrim::TableCellRange range;
            if (!state->tableTextSel && currentTableSelection(table, range)) {
                const std::wstring tsv = jrim::TableRangeToTsv(table, range);
                if (auto* cb = wui::ClipboardSystem::Get()) cb->SetText(tsv);
                state->clipboardFromCells = true;
                state->clipboardText = tsv;
                if (cut) {
                    jrim::ClearTableRange(table, range);
                    commitTable(state->tableSelBlock, table, range);
                }
                return;
            }
        }
        const size_t anchor = state->selAnchor == static_cast<size_t>(-1)
                                  ? state->caret : state->selAnchor;
        const size_t a = std::min(anchor, state->caret);
        const size_t b = std::max(anchor, state->caret);
        if (a == b) return;
        if (auto* cb = wui::ClipboardSystem::Get()) {
            // Snapped to code-point boundaries: a caret that landed mid-sequence
            // would otherwise put a truncated UTF-8 tail on the clipboard.
            const size_t ca = state->buffer.AlignDown(a);
            const size_t cbEnd = state->buffer.AlignDown(b);
            const std::wstring text = wui::Utf8ToWide(state->buffer.Slice(ca, cbEnd - ca));
            cb->SetText(text);
            state->clipboardFromCells = false;
            state->clipboardText = text;
        }
        if (cut) state->EditAt(a, b - a, "");
    };
    // Attachments live in an "assets" folder next to the Markdown file, so
    // documents in the same directory share one attachment folder.
    auto assetsDirForDoc = [&]() -> std::filesystem::path {
        std::filesystem::path dir;
        if (!state->filePath.empty()) {
            dir = std::filesystem::path(state->filePath).parent_path();
        } else {
            std::error_code ec;
            dir = std::filesystem::current_path(ec);
            if (ec) return {};
        }
        std::error_code ec;
        const auto assets = dir / L"assets";
        std::filesystem::create_directories(assets, ec);
        return assets;
    };
    auto insertImageMarkup = [&](const std::wstring& relative) {
        state->EditAt(state->caret, 0, wui::WideToUtf8(L"![](" + relative + L")"));
    };
    auto uniqueName = [](const std::filesystem::path& dir, const std::wstring& stem,
                         const std::wstring& ext) {
        namespace fs = std::filesystem;
        std::error_code ec;
        std::wstring name = stem + ext;
        int suffix = 2;
        while (fs::exists(dir / name, ec)) {
            name = stem + L" " + std::to_wstring(suffix++) + ext;
        }
        return name;
    };
    // Copies a picked or pasted image into the document's assets folder and
    // inserts the markup. Both entry points share this so they behave the same.
    // "assets/..." only resolves once the document has a folder of its own.
    auto requireSavedDoc = [&]() -> bool {
        if (!state->filePath.empty()) return true;
        MessageBoxW(nullptr, L"请先保存文档，图片会复制到文档同级的 assets 目录。",
                    L"插入图片", MB_ICONINFORMATION | MB_OK);
        return false;
    };
    auto attachImageFile = [&](const std::filesystem::path& src) -> bool {
        if (!requireSavedDoc()) return false;
        const auto assets = assetsDirForDoc();
        std::error_code ec;
        const auto warn = [](const std::wstring& why) {
            MessageBoxW(nullptr, why.c_str(), L"插入图片", MB_ICONWARNING | MB_OK);
        };
        if (!std::filesystem::is_regular_file(src, ec)) {
            warn(L"找不到这个图片文件：\n" + src.wstring());
            return false;
        }
        const std::wstring name =
            uniqueName(assets, src.stem().wstring(), src.extension().wstring());
        const auto target = assets / name;
        std::filesystem::copy_file(src, target, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            // A failed copy used to be silent, which read as "nothing happened".
            warn(L"无法复制到：" + target.wstring() + L"\n" +
                 wui::Utf8ToWide(ec.message()));
            return false;
        }
        insertImageMarkup(L"assets/" + name);
        return true;
    };
    // Files copied in Explorer arrive as CF_HDROP; keep the image ones so a
    // Ctrl+V attaches them the same way a picked file is attached.
    auto clipboardImageFiles = []() {
        std::vector<std::filesystem::path> files;
        if (!IsClipboardFormatAvailable(CF_HDROP) || !OpenClipboard(nullptr)) return files;
        if (HANDLE handle = GetClipboardData(CF_HDROP)) {
            auto* drop = static_cast<HDROP>(handle);
            const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                const UINT len = DragQueryFileW(drop, i, nullptr, 0);
                if (len == 0) continue;
                std::wstring path(static_cast<size_t>(len) + 1, L'\0');
                if (DragQueryFileW(drop, i, path.data(), len + 1) != len) continue;
                path.resize(len);
                std::wstring ext = std::filesystem::path(path).extension().wstring();
                std::transform(ext.begin(), ext.end(), ext.begin(),
                               [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
                if (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".gif" ||
                    ext == L".bmp" || ext == L".webp") {
                    files.emplace_back(path);
                }
            }
        }
        CloseClipboard();
        return files;
    };
    auto pasteText = [&]() {
        std::wstring text;
        if (auto* cb = wui::ClipboardSystem::Get()) text = cb->GetText();
        if (!text.empty()) {
            jrim::TableData table;
            jrim::TableCellRange range;
            const bool cellTarget =
                !state->tableTextSel && currentTableSelection(table, range);
            const bool fromCells =
                jrim::ClipboardKindOf(text, state->clipboardFromCells,
                                      state->clipboardText) == jrim::ClipboardKind::Cells;
            if (cellTarget && fromCells) {
                // Cell selection + cell copy: write a grid into the selected cells.
                const jrim::TableCellRange pasted =
                    jrim::PasteTableTsv(table, range.row0, range.col0, text);
                commitTable(state->tableSelBlock, table, pasted);
                state->clipboardText = text;
                return;
            }
            // Character selection (or plain-text clipboard): replace the selected
            // characters and leave the caret after the inserted text, even when
            // the caret happens to sit inside a table cell.
            const std::string utf8 = wui::WideToUtf8(text);
            size_t at = state->caret;
            size_t remove = 0;
            if (state->selAnchor != static_cast<size_t>(-1)) {
                at = std::min(state->selAnchor, state->caret);
                remove = std::max(state->selAnchor, state->caret) - at;
            }
            state->EditAt(at, remove, utf8);
            return;
        }
        // A screenshot on the clipboard becomes an attachment rather than text.
        if (ClipboardHasImage() && requireSavedDoc()) {
            const auto assets = assetsDirForDoc();
            const std::wstring name = uniqueName(assets, L"粘贴图片", L".png");
            if (SaveClipboardImageAsPng((assets / name).wstring())) {
                insertImageMarkup(L"assets/" + name);
                return;
            }
        }
        // An image file copied from Explorer is attached from source.
        for (const auto& file : clipboardImageFiles()) {
            if (attachImageFile(file)) return;
        }
    };
    auto insertHeading = [&](int level) {
        const std::wstring prefix(static_cast<size_t>(level), L'#');
        const size_t lineStart = state->buffer.LineStart(state->buffer.LineOf(state->caret));
        state->EditAt(lineStart, 0, wui::WideToUtf8(prefix + L" "));
    };
    // Drop a ready-to-edit 2x2 grid at the current line. A leading newline keeps
    // an existing line intact; the caret lands in the first header cell so the
    // user can type straight away. Parsing runs from the edit via EditAt.
    auto insertTable = [&]() {
        const size_t line = state->buffer.LineOf(state->caret);
        const size_t lineStart = state->buffer.LineStart(line);
        const std::string grid = jrim::MakeTableSkeleton(2, 1);
        const bool leadingNl = state->buffer.LineEnd(line) > lineStart;
        const std::string inserted = (leadingNl ? "\n" : "") + grid;
        const size_t prefix = leadingNl ? 1 : 0;
        state->EditAt(lineStart, 0, inserted);
        state->caret = lineStart + prefix + TableCellOffset(inserted, prefix, 0);
        state->selAnchor = static_cast<size_t>(-1);
        state->tableSelActive = false;
        state->ParseBudget(kParseFrameLines, 4.0);
        source->RevealCaret();
        if (state->mode == Mode::Split || state->mode == Mode::Preview) preview->RevealLine(line + prefix);
    };
    // Insert a fenced block at the start of the current line; an existing line
    // keeps its text after the closing fence. `caretInBlock` is the byte offset
    // inside `block` where the caret should land.
    auto insertBlockAtCaretLine = [&](const std::string& block, size_t caretInBlock) {
        const size_t line = state->buffer.LineOf(state->caret);
        const size_t lineStart = state->buffer.LineStart(line);
        const bool leadingNl = state->buffer.LineEnd(line) > lineStart;
        const std::string inserted = (leadingNl ? "\n" : "") + block;
        const size_t prefix = leadingNl ? 1 : 0;
        state->EditAt(lineStart, 0, inserted);
        state->caret = lineStart + prefix + caretInBlock;
        state->selAnchor = static_cast<size_t>(-1);
        state->activeVerbatim = static_cast<size_t>(-1);
        source->RevealCaret();
        if (state->mode == Mode::Split || state->mode == Mode::Preview) {
            preview->RevealLine(line + prefix);
        }
    };
    auto insertCodeBlock = [&]() {
        const std::string block = "```\n\n```\n";
        insertBlockAtCaretLine(block, 4); // empty line between the fences
    };
    auto insertMermaidBlock = [&]() {
        const std::string body = "flowchart TD\n    A[开始] --> B[结束]\n";
        const std::string block = "```mermaid\n" + body + "\n```\n";
        insertBlockAtCaretLine(block, std::string("```mermaid\n").size() + body.size());
    };
    auto insertImageFromFile = [&]() {
        wui::FileDialogRequest req;
        req.title = L"插入图片";
        req.filters = {{L"图片文件", L"*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.webp"},
                       {L"所有文件", L"*.*"}};
        const auto result = dialogs->ShowOpen(req);
        if (!result.accepted || result.paths.empty()) return;
        attachImageFile(std::filesystem::path(result.paths.front()));
    };
    // Right-click insert menu shared by the source and preview surfaces.
    auto showInsertMenu = [&](wui::Point anchor) {
        std::vector<wui::PopupMenuItem> items;
        auto add = [&](const wchar_t* text, std::function<void()> fn) {
            wui::PopupMenuItem item;
            item.text = text;
            item.command = command(std::move(fn));
            items.push_back(item);
        };
        add(L"插入一级标题", [&]() { insertHeading(1); });
        add(L"插入二级标题", [&]() { insertHeading(2); });
        add(L"插入三级标题", [&]() { insertHeading(3); });
        items.push_back(separator());
        add(L"插入表格", insertTable);
        add(L"插入代码段", insertCodeBlock);
        add(L"插入 Mermaid", insertMermaidBlock);
        auto linkItem = wui::PopupMenuItem{};
        linkItem.text = L"插入链接";
        linkItem.command = command([&]() {
            state->EditAt(state->caret, 0, wui::WideToUtf8(L"[](https://)"));
        });
        items.push_back(linkItem);
        add(L"插入图片…", insertImageFromFile);
        host->ShowMenu(std::move(items), anchor);
    };
    // PingCode-style table context menu for the preview surfaces. Items act on
    // the right-clicked cell and on the current cell-range selection.
    auto showTableMenu = [&](wui::Point anchor) {
        const size_t blockIndex = state->tableBlock;
        jrim::TableData table;
        if (!loadTableAt(blockIndex, table)) {
            showInsertMenu(anchor);
            return;
        }
        const size_t row = std::min(state->tableRow, table.rows.size());
        const size_t col = std::min(state->tableCol, table.header.size() - 1);
        jrim::TableCellRange sel;
        sel.row0 = state->tableSelRow0;
        sel.col0 = state->tableSelCol0;
        sel.row1 = state->tableSelRow1;
        sel.col1 = state->tableSelCol1;
        sel.Normalize();
        sel.row0 = std::min(sel.row0, table.rows.size());
        sel.row1 = std::min(sel.row1, table.rows.size());
        sel.col0 = std::min(sel.col0, table.header.size() - 1);
        sel.col1 = std::min(sel.col1, table.header.size() - 1);

        std::vector<wui::PopupMenuItem> items;
        auto add = [&](const wchar_t* text, const wchar_t* icon, bool enabled,
                       std::function<void()> fn) {
            wui::PopupMenuItem item;
            item.kind = wui::PopupMenuItem::Kind::Command;
            item.text = text;
            item.icon = wui::WideToUtf8(icon);
            item.enabled = enabled;
            item.command = command(std::move(fn));
            items.push_back(std::move(item));
        };
        auto addSep = [&]() { items.push_back(separator()); };

        add(L"向下插入 1 行", L"↓", true, [&, blockIndex, row]() {
            jrim::TableData t;
            if (!loadTableAt(blockIndex, t)) return;
            const size_t r = std::min(row, t.rows.size());
            size_t newRow = 0;
            if (r == 0) { jrim::InsertRow(t, 0, true); newRow = 1; }
            else { jrim::InsertRow(t, r - 1, false); newRow = r + 1; }
            newRow = std::min(newRow, t.rows.size());
            commitTable(blockIndex, t, {newRow, 0, newRow, 0});
        });
        add(L"向左插入 1 列", L"←", true, [&, blockIndex, row, col]() {
            jrim::TableData t;
            if (!loadTableAt(blockIndex, t)) return;
            const size_t r = std::min(row, t.rows.size());
            const size_t c = std::min(col, t.header.size() - 1);
            jrim::InsertColumn(t, c, true);
            commitTable(blockIndex, t, {r, c, r, c});
        });
        add(L"向右插入 1 列", L"→", true, [&, blockIndex, row, col]() {
            jrim::TableData t;
            if (!loadTableAt(blockIndex, t)) return;
            const size_t r = std::min(row, t.rows.size());
            const size_t c = std::min(col, t.header.size() - 1);
            jrim::InsertColumn(t, c, false);
            const size_t nc = std::min(c + 1, t.header.size() - 1);
            commitTable(blockIndex, t, {r, nc, r, nc});
        });
        addSep();
        add(L"清空选中区域", L"×", true, [&, blockIndex, sel]() {
            jrim::TableData t;
            if (!loadTableAt(blockIndex, t)) return;
            jrim::ClearTableRange(t, sel);
            commitTable(blockIndex, t, sel);
        });
        addSep();
        add(L"删除所在行", L"−", row >= 1, [&, blockIndex, row, col]() {
            if (row < 1) return;
            jrim::TableData t;
            if (!loadTableAt(blockIndex, t) || row - 1 >= t.rows.size()) return;
            jrim::DeleteRow(t, row - 1);
            const size_t nr = std::min(row, t.rows.size());
            const size_t c = std::min(col, t.header.size() - 1);
            commitTable(blockIndex, t, {nr, c, nr, c});
        });
        add(L"删除所在列", L"−", table.header.size() > 1,
            [&, blockIndex, row, col]() {
                jrim::TableData t;
                if (!loadTableAt(blockIndex, t) || t.header.size() <= 1) return;
                const size_t r = std::min(row, t.rows.size());
                const size_t c = std::min(col, t.header.size() - 1);
                jrim::DeleteColumn(t, c);
                const size_t nc = std::min(c, t.header.size() - 1);
                commitTable(blockIndex, t, {r, nc, r, nc});
            });
        addSep();
        add(L"删除表格", L"×", true, [&, blockIndex]() {
            if (blockIndex >= state->doc.blocks.size()) return;
            const jrim::Block block = state->doc.blocks[blockIndex];
            if (block.kind != jrim::BlockKind::Table || block.end <= block.start) return;
            const size_t at = block.start;
            state->EditAt(block.start, block.end - block.start, "");
            state->caret = std::min(at, state->buffer.Size());
            state->selAnchor = static_cast<size_t>(-1);
            state->tableSelActive = false;
            state->ParseBudget(kParseFrameLines, 4.0);
            if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
        });
        host->ShowMenu(std::move(items), anchor);
    };
    // Code block language picker: the preview paints a clickable pill at the
    // top-right of every code block (Mermaid included). Picking an entry
    // rewrites the opening fence line through AppState, so highlighting, the
    // Mermaid detector, undo and the dirty flag all follow the edit.
    auto showLanguageMenu = [&](size_t blockIndex, wui::Point anchor) {
        if (blockIndex >= state->doc.blocks.size()) return;
        const jrim::Block block = state->doc.blocks[blockIndex];
        if (block.kind != jrim::BlockKind::Code) return;
        std::string current = block.language;
        std::transform(current.begin(), current.end(), current.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const auto sameLanguage = [&](const char* id) {
            const std::string want = id;
            if (want.empty()) return current.empty();
            if (current == want) return true;
            if (want == "cpp") {
                return current == "c++" || current == "c" ||
                       current == "h" || current == "hpp";
            }
            if (want == "python") return current == "py";
            if (want == "javascript") {
                return current == "js" || current == "ts" || current == "typescript";
            }
            if (want == "rust") return current == "rs";
            return false;
        };
        struct Choice {
            const char* id;
            const wchar_t* label;
        };
        static const Choice kChoices[] = {
            {"", L"纯文本"},        {"cpp", L"cpp"},
            {"python", L"python"},  {"javascript", L"javascript"},
            {"java", L"java"},      {"go", L"go"},
            {"rust", L"rust"},      {"sql", L"sql"},
            {"json", L"json"},      {"mermaid", L"mermaid"},
        };
        std::vector<wui::PopupMenuItem> items;
        wui::PopupMenuItem header;
        header.kind = wui::PopupMenuItem::Kind::Header;
        header.text = L"代码块语言";
        items.push_back(std::move(header));
        for (const Choice& choice : kChoices) {
            wui::PopupMenuItem item;
            item.kind = wui::PopupMenuItem::Kind::Command;
            item.text = choice.label;
            if (sameLanguage(choice.id)) item.icon = wui::WideToUtf8(L"✓");
            item.command = command([&, blockIndex, id = std::string(choice.id)]() {
                if (state->SetCodeLanguage(blockIndex, id)) {
                    if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
                }
            });
            items.push_back(std::move(item));
        }
        host->ShowMenu(std::move(items), anchor);
    };
    source->OnContextMenuRequest = showInsertMenu;
    preview->OnContextMenuRequest = showInsertMenu;
    preview->OnTableContextMenuRequest = showTableMenu;
    preview->OnCodeLanguageRequest = showLanguageMenu;
    // Ctrl+click on a rendered link opens it in the system browser.
    preview->OnOpenLink = [](const std::string& url) {
        if (url.empty()) return;
        const std::wstring target = wui::Utf8ToWide(url);
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };
    source->OnPaste = [pasteText]() { pasteText(); };
    openFind = [&]() {
        state->findOpen = true;
        state->findTab = 0;
        state->findPos = static_cast<size_t>(-1);
        state->findHit = 0;
        host->FocusWidget(findBar.get());
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };

    // Defer the theme commit's settings write off the click stack so the swatch
    // dismiss animation starts on the very next frame without an I/O hitch.
    float themeCommitSaveIn = -1.0f;
    JmarkHost::Options options;
    options.title = L"Jmark — 原生 Markdown 编辑器";
    options.theme = [state]() { return state->theme; };
    options.onThemePreview = [state, root](Theme t) {
        state->theme = t; // 内存预览：不写设置，移开/取消时由色卡浮层恢复原主题
        root->Invalidate(wui::AffectsRender);
    };
    options.onThemeCommit = [state, root, &themeCommitSaveIn](Theme t) {
        state->theme = t;
        root->Invalidate(wui::AffectsRender);
        themeCommitSaveIn = 0.0f;
    };
    options.onFontZoom = [&](float steps) {
        if (!state->ZoomFont(steps)) return;
        root->Invalidate(wui::AffectsMeasure | wui::AffectsRender);
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };
    options.onDropFile = [&](const std::wstring& path) {
        std::wstring ext = std::filesystem::path(path).extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(std::towlower(c));
        });
        if (ext != L".md" && ext != L".markdown" && ext != L".txt") return;
        if (openPathInTabWithMode) openPathInTabWithMode(path, Mode::Preview);
    };
    // Document shortcuts only apply when a document surface has focus; the
    // find bar and help cards handle their own keys (e.g. Ctrl+A / Ctrl+V).
    const auto documentFocused = [&]() {
        auto* f = host->FocusedWidget();
        return !state->showWelcome && (f == source.get() || f == preview.get());
    };
    const auto formatCommand = [&](FormatCommand cmd) {
        return command([state, documentFocused, cmd]() {
            if (documentFocused()) state->ApplyFormat(cmd);
        });
    };
    const auto openFindTab = [&](int tab) {
        openFind();
        state->findTab = tab;
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };

    // Mode switching: Ctrl+E toggles Source <-> Preview (Obsidian); Ctrl+/
    // toggles source mode and Ctrl+Alt+\ toggles split preview (Typora/Inkora);
    // Ctrl+Shift+V stays as the VSCode-compatible preview toggle.
    const auto switchMode = [&](Mode target, bool focusSource) {
        if (state->mode != target) state->previousMode = state->mode;
        run(target == Mode::Source ? Command::ModeSource
            : target == Mode::Split ? Command::ModeSplit
                                    : Command::ModePreview);
        host->FocusWidget(focusSource ? static_cast<wui::Widget*>(source.get())
                                      : static_cast<wui::Widget*>(preview.get()));
    };
    const auto togglePreview = [&]() {
        const Mode back = state->previousMode == Mode::Split ? Mode::Split : Mode::Source;
        switchMode(state->mode == Mode::Preview ? back : Mode::Preview,
                   state->mode == Mode::Preview);
    };

    options.accelerators = {
        {L"Ctrl+N", command([run]() { run(Command::New); })},
        {L"Ctrl+O", command([run]() { run(Command::Open); })},
        {L"Ctrl+S", command([run]() { run(Command::Save); })},
        {L"Ctrl+Shift+S", command([run]() { run(Command::SaveAs); })},
        {L"Ctrl+P", command([run]() { run(Command::ExportPdf); })},
        {L"Ctrl+Z", command([state]() { state->Undo(); })},
        {L"Ctrl+Y", command([state]() { state->Redo(); })},
        {L"Ctrl+Shift+Z", command([state]() { state->Redo(); })},
        {L"Ctrl+C", command([copySelection]() { copySelection(false); })},
        {L"Ctrl+X", command([copySelection]() { copySelection(true); })},
        {L"Ctrl+V", command([pasteText]() { pasteText(); })},
        {L"Ctrl+F", command([openFindTab]() { openFindTab(0); })},
        {L"Ctrl+H", command([openFindTab]() { openFindTab(1); })},
        {L"F3", command([state, revealFindLine]() {
            if (state->FindNext(true)) revealFindLine(state->buffer.LineOf(state->findPos));
        })},
        {L"Shift+F3", command([state, revealFindLine]() {
            if (state->FindNext(false)) revealFindLine(state->buffer.LineOf(state->findPos));
        })},
        // View switching: Ctrl+E (Obsidian), Ctrl+Shift+V (VSCode), Ctrl+/
        // source mode and Ctrl+Alt+\ split preview (Typora / Inkora).
        {L"Ctrl+E", command([togglePreview]() { togglePreview(); })},
        {L"Ctrl+Shift+V", command([togglePreview]() { togglePreview(); })},
        {L"Ctrl+/", command([switchMode, state]() {
            const Mode back = state->previousMode == Mode::Split ? Mode::Split : Mode::Preview;
            switchMode(state->mode == Mode::Source ? back : Mode::Source,
                       state->mode != Mode::Source);
        })},
        {L"Ctrl+Alt+\\", command([switchMode, state]() {
            const Mode back = state->previousMode == Mode::Preview ? Mode::Preview : Mode::Source;
            switchMode(state->mode == Mode::Split ? back : Mode::Split, true);
        })},
        // Sidebar toggles (Typora / Inkora).
        {L"Ctrl+Shift+L", command([state, hostPtr = host.get()]() {
            state->sidebarOpen = !state->sidebarOpen;
            if (hostPtr->Window()) InvalidateRect(hostPtr->Window(), nullptr, FALSE);
        })},
        {L"Ctrl+Shift+1", command([state, hostPtr = host.get()]() {
            state->sidebarOpen = true;
            state->sidebarPage = 1;
            if (hostPtr->Window()) InvalidateRect(hostPtr->Window(), nullptr, FALSE);
        })},
        {L"Ctrl+Shift+3", command([state, hostPtr = host.get()]() {
            state->sidebarOpen = true;
            state->sidebarPage = 0;
            if (hostPtr->Window()) InvalidateRect(hostPtr->Window(), nullptr, FALSE);
        })},
        // Inline formatting (Typora / Obsidian / Inkora).
        {L"Ctrl+B", formatCommand(FormatCommand::Bold)},
        {L"Ctrl+I", formatCommand(FormatCommand::Italic)},
        {L"Ctrl+`", formatCommand(FormatCommand::InlineCode)},
        {L"Ctrl+Shift+`", formatCommand(FormatCommand::Strike)},
        {L"Ctrl+Shift+H", formatCommand(FormatCommand::Highlight)},
        {L"Ctrl+M", formatCommand(FormatCommand::InlineMath)},
        {L"Ctrl+K", formatCommand(FormatCommand::Link)},
        {L"Ctrl+Shift+I", formatCommand(FormatCommand::Image)},
        {L"Ctrl+\\", formatCommand(FormatCommand::ClearFormat)},
        // Headings.
        {L"Ctrl+1", formatCommand(FormatCommand::Heading1)},
        {L"Ctrl+2", formatCommand(FormatCommand::Heading2)},
        {L"Ctrl+3", formatCommand(FormatCommand::Heading3)},
        {L"Ctrl+4", formatCommand(FormatCommand::Heading4)},
        {L"Ctrl+5", formatCommand(FormatCommand::Heading5)},
        {L"Ctrl+6", formatCommand(FormatCommand::Heading6)},
        {L"Ctrl+0", formatCommand(FormatCommand::Paragraph)},
        {L"Ctrl+=", formatCommand(FormatCommand::HeadingUp)},
        {L"Ctrl+-", formatCommand(FormatCommand::HeadingDown)},
        // Block insertion.
        {L"Ctrl+Alt+T", formatCommand(FormatCommand::InsertTable)},
        {L"Ctrl+Alt+C", formatCommand(FormatCommand::InsertCode)},
        {L"Ctrl+Alt+B", formatCommand(FormatCommand::InsertMath)},
        {L"Ctrl+Alt+Q", formatCommand(FormatCommand::InsertQuote)},
        {L"Ctrl+Alt+O", formatCommand(FormatCommand::InsertOrderedList)},
        {L"Ctrl+Alt+U", formatCommand(FormatCommand::InsertBulletList)},
        {L"Ctrl+Alt+X", formatCommand(FormatCommand::InsertTaskList)},
        {L"Ctrl+]", formatCommand(FormatCommand::Indent)},
        {L"Ctrl+[", formatCommand(FormatCommand::Outdent)},
    };
    options.priorityAccelerators = {L"Ctrl+Shift+V", L"Ctrl+E", L"Ctrl+/", L"Ctrl+Alt+\\"};

    // Executes a slash command by replacing the live `/query` range with the
    // command's Markdown snippet, then placing the caret/selection inside it.
    auto executeSlashCommand = [&](size_t slashPos, SlashKind kind) {
        if (state->showWelcome) return;
        const size_t caret = std::min(state->caret, state->buffer.Size());
        const size_t line = state->buffer.LineOf(caret);
        const size_t lineStart = state->buffer.LineStart(line);
        const std::string lineText = state->buffer.Line(line);
        if (slashPos < lineStart || slashPos > lineStart + lineText.size()) return;
        const Block* block = state->doc.BlockForLine(line);
        const bool inCode = block &&
            (block->kind == BlockKind::Code || block->kind == BlockKind::Math);
        const SlashTrigger trig = DetectSlashTrigger(lineText, caret - lineStart, inCode);
        if (!trig.active || lineStart + trig.slashRel != slashPos) return;

        const std::string beforeSlash = lineText.substr(0, slashPos - lineStart);
        bool afterText = false;
        for (char c : beforeSlash) {
            if (c != ' ' && c != '\t') { afterText = true; break; }
        }
        const SlashInsertion ins = BuildSlashInsertion(kind, afterText);
        state->EditAt(slashPos, caret - slashPos, ins.text);
        state->caret = std::min(state->buffer.Size(), slashPos + ins.caret);
        state->selAnchor = ins.selAnchor == static_cast<size_t>(-1)
            ? static_cast<size_t>(-1)
            : std::min(state->buffer.Size(), slashPos + ins.selAnchor);
        state->caretColumn = -1;
        state->tableSelActive = false;
        state->ParseBudget(kParseFrameLines, 4.0);
        preview->Invalidate(wui::AffectsRender);
        source->Invalidate(wui::AffectsRender);
    };

    // Runs every frame: keeps the slash menu anchored to the live `/query` token
    // in the focused editor (works with IME commits because text is read back
    // from AppState rather than intercepted per keystroke).
    auto syncSlashMenu = [&]() {
        auto closeMenu = [&]() {
            if (host->IsSlashMenuOpen()) host->CloseSlashMenu();
        };
        auto* focus = host->FocusedWidget();
        const bool sourceFocus = (focus == source.get());
        const bool previewFocus = (focus == preview.get()) && state->mode != Mode::Source;
        const bool hasSelection =
            state->selAnchor != static_cast<size_t>(-1) && state->selAnchor != state->caret;
        if (state->showWelcome || (!sourceFocus && !previewFocus) || hasSelection) {
            slashSession = {};
            closeMenu();
            return;
        }
        const size_t caret = std::min(state->caret, state->buffer.Size());
        const size_t line = state->buffer.LineOf(caret);
        const size_t lineStart = state->buffer.LineStart(line);
        const std::string lineText = state->buffer.Line(line);
        const Block* block = state->doc.BlockForLine(line);
        const bool inCode = block &&
            (block->kind == BlockKind::Code || block->kind == BlockKind::Math);
        const SlashTrigger trig = DetectSlashTrigger(lineText, caret - lineStart, inCode);
        if (!trig.active) {
            slashSession = {};
            closeMenu();
            return;
        }

        const size_t slashPos = lineStart + trig.slashRel;
        if (slashSession.slashPos != slashPos) {
            slashSession = {slashPos, false};
        } else if (!host->IsSlashMenuOpen()) {
            // Closed by Esc, outside click or overlay replacement: keep it closed
            // for this `/` until the token is edited or the caret leaves it.
            slashSession.suppressed = true;
        }
        if (slashSession.suppressed) {
            closeMenu();
            return;
        }
        if (!host->IsSlashMenuOpen() && host->HasOtherOverlay()) return;

        const wui::CompositionCaret anchor = focus->ImeCaret();
        if (!host->IsSlashMenuOpen()) {
            host->ShowSlashMenu(trig.query, anchor,
                [&, slashPos](SlashKind kind) { executeSlashCommand(slashPos, kind); });
        } else {
            host->UpdateSlashMenu(trig.query, anchor);
        }
    };

    bool firstFrame = true;
    options.onFrame = [&](float dt) -> bool {
        state->frameMs = static_cast<double>(dt) * 1000.0;
        if (themeCommitSaveIn >= 0.0f) {
            themeCommitSaveIn += dt;
            if (themeCommitSaveIn >= 0.16f) {
                themeCommitSaveIn = -1.0f;
                if (saveWorkspaceSettings) saveWorkspaceSettings();
            }
        }
        syncSlashMenu();
        if (firstFrame) {
            firstFrame = false;
            state->firstFrameMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - started).count();
        }
        if (state->doc.revision != seenRevision) {
            lastEdit = std::chrono::steady_clock::now();
            seenRevision = state->doc.revision;
        }
        if (!state->showWelcome && state->doc.revision != savedRevision &&
            std::chrono::steady_clock::now() - lastEdit > std::chrono::milliseconds(900)) {
            autoSaveNow();
        }
        // First screen: a bounded prefix. The tail is streamed on later frames,
        // so a 100 MB file never blocks the UI thread.
        const bool animating = status->AdvanceAnimations(dt);
        return state->ParseBudget(kParseFrameLines, 2.0) || animating;
    };
    options.onClosing = [&]() -> bool {
        autoSaveNow();
        if (saveWorkspaceSettings) saveWorkspaceSettings();
        SaveRecent(recent);
        return true;
    };

    const bool pendingRestore = hasDraft && !draft.content.empty() &&
                                !draft.path.empty() && startup.empty();
    state->ParseBudget(kParseFrameLines, 4.0); // first-screen budget before the first paint
    options.onFrame = [base = std::move(options.onFrame), &host, &state, &draft, &recent,
                       &welcome, &openPathInTab, &activeTab, &tabs,
                       &setSidebarRootFromState, &syncTabs, &saveWorkspaceSettings,
                       toWelcomeRecent, pendingRestore, first = true](float dt) mutable {
        const bool keep = base(dt);
        if (first && pendingRestore) {
            first = false;
            const auto onRestoreChoice = [&](int result) {
                if (result == 0) {
                    // Restoring a draft is not a save: keep the disk version as
                    // the rollback point so "关闭且不保存" can still undo it.
                    AppState onDisk;
                    const bool diskLoaded = onDisk.OpenFile(draft.path);
                    state->filePath = draft.path;
                    state->fileName = draft.name.empty() ? L"未命名.md" : draft.name;
                    state->SetText(draft.content);
                    state->baseline = diskLoaded ? onDisk.baseline : nullptr;
                    state->dirty = draft.dirty;
                    state->showWelcome = false;
                } else {
                    ClearDraft();
                    if (openPathInTab && !draft.path.empty()) {
                        openPathInTab(draft.path);
                    } else {
                        state->showWelcome = true;
                    }
                }
                if (activeTab < tabs.size()) tabs[activeTab] = state->Capture();
                setSidebarRootFromState();
                syncTabs();
                if (saveWorkspaceSettings) saveWorkspaceSettings();
            };
            const std::wstring message = L"上次退出时有未保存的编辑内容（" + draft.name +
                L"）。\n\n是否恢复？\n选择“从磁盘重载”将打开该文件在磁盘上的版本。";
            host->ShowConfirm(L"恢复未保存的内容", message, {L"恢复", L"从磁盘重载"}, onRestoreChoice);
        } else {
            first = false;
        }
        return keep;
    };
    return host->Run(instance, root, options);
}

