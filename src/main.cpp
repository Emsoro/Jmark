// SPDX-License-Identifier: MIT
// JmarkRimix — native Markdown editor on the Werfs framework.
#include <windows.h>
#include <shellapi.h>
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
#include "Persist.h"
#include "FileDialog.h"
#include "JmarkHost.h"
#include "Mvvm.h"
#include "Table.h"
#include "Theme.h"
#include "Widgets.h"

namespace {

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

std::wstring FindSample() {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(L"JmarkSample.md", ec)) return L"JmarkSample.md";
    wchar_t module[MAX_PATH]{};
    GetModuleFileNameW(nullptr, module, MAX_PATH);
    const fs::path candidate = fs::path(module).parent_path() / "JmarkSample.md";
    if (fs::exists(candidate, ec)) return candidate.wstring();
    return {};
}

std::string ReadSample(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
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

void ApplyTableCommand(jrim::AppState& state, jrim::Command cmd) {
    if (state.tableBlock >= state.doc.blocks.size()) return;
    const jrim::Block block = state.doc.blocks[state.tableBlock];
    if (block.kind != jrim::BlockKind::Table || block.end <= block.start) return;

    jrim::TableData table = jrim::ParseTable(
        state.buffer.Slice(block.start, block.end - block.start));
    const size_t row = std::min(state.tableRow, table.rows.size() > 0 ? table.rows.size() - 1 : 0);
    const size_t col = std::min(state.tableCol, table.header.size() > 0 ? table.header.size() - 1 : 0);
    size_t targetRow = row;
    size_t targetCol = col;
    switch (cmd) {
        case jrim::Command::RowAbove:
            jrim::InsertRow(table, row, true); targetRow = row; targetCol = 0; break;
        case jrim::Command::RowBelow:
            jrim::InsertRow(table, row, false); targetRow = row + 1; targetCol = 0; break;
        case jrim::Command::RowDelete:
            jrim::DeleteRow(table, row); targetRow = row; targetCol = 0; break;
        case jrim::Command::ColLeft:
            jrim::InsertColumn(table, col, true); break;
        case jrim::Command::ColRight:
            jrim::InsertColumn(table, col, false); targetCol = col + 1; break;
        case jrim::Command::ColDelete:
            jrim::DeleteColumn(table, col); break;
        default: return;
    }
    targetRow = std::min(targetRow, table.rows.empty() ? 0 : table.rows.size() - 1);
    targetCol = std::min(targetCol, table.header.empty() ? 0 : table.header.size() - 1);
    const std::string serialized = jrim::SerializeTable(table);
    const size_t line = table.rows.empty() ? 0 : targetRow + 2;
    const size_t cell = TableCellOffset(serialized, line, targetCol);

    state.EditAt(block.start, block.end - block.start, serialized);
    state.caret = block.start + cell;
    state.selAnchor = static_cast<size_t>(-1);
    state.tableRow = targetRow;
    state.tableCol = targetCol;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    using namespace jrim;
    const auto started = std::chrono::steady_clock::now();
    auto state = std::make_shared<AppState>();

    const PersistSettings settings = LoadSettings();
    state->theme = settings.theme;
    state->mode = settings.mode;
    state->splitRatio = settings.splitRatio;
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

    auto dialogs = std::unique_ptr<wui::IFileDialogService>(wui::CreateWin32FileDialogService());
    wui::SetFileDialogService(dialogs.get());

    auto host = std::make_unique<JmarkHost>();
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
            if (state->OpenFile(result.paths.front())) {
                PushRecent(recent, state->filePath, state->fileName);
                state->OnCommand(Command::ModeSplit);
            }
        }
    };
    auto saveFile = [&](bool as) {
        if (as || state->filePath.empty()) {
            wui::FileDialogRequest req;
            req.title = L"保存 Markdown 文档";
            req.defaultExtension = L"md";
            req.suggestedName = state->fileName;
            req.filters = {{L"Markdown 文件", L"*.md"}, {L"所有文件", L"*.*"}};
            const auto result = dialogs->ShowSave(req);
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
    };

    auto run = [&](Command cmd) {
        switch (cmd) {
            case Command::New:
                state->filePath.clear();
                state->fileName = L"未命名.md";
                state->SetText("");
                state->showWelcome = false;
                state->dirty = false;
                ClearDraft();
                state->OnCommand(Command::ModeSplit);
                break;
            case Command::Open: openFile(); break;
            case Command::Save: saveFile(false); break;
            case Command::SaveAs: saveFile(true); break;
            case Command::Exit: host->CloseWindow(); break;
            case Command::ModeSource:
            case Command::ModeSplit:
            case Command::ModePreview:
                state->mode = static_cast<Mode>(static_cast<int>(cmd) -
                    static_cast<int>(Command::ModeSource));
                state->showWelcome = false;
                SaveSettings({state->theme, state->mode, state->splitRatio});
                break;
            case Command::Theme:
                state->theme = CycleTheme(state->theme);
                SaveSettings({state->theme, state->mode, state->splitRatio});
                break;
            case Command::Help:
                MessageBoxW(host->Window(),
                    L"Ctrl+N 新建  Ctrl+O 打开  Ctrl+S 保存  Ctrl+Shift+S 另存为\n"
                    L"Ctrl+Z/Y 撤销/重做  Ctrl+A/C/V/X 全选/复制/粘贴/剪切\n"
                    L"Ctrl+F 查找  F3/Shift+F3 下一个/上一个\n"
                    L"主题循环：宣纸 / 护眼 / 霓虹蓝 / 晨樱 / 薰衣草 / 奶咖 / 暗色\n"
                    L"标题栏「即时 / 分屏」可切换模式；文件/编辑/视图菜单包含全部命令；"
                    L"支持拖拽 md 文件到窗口打开。",
                    L"JmarkRimix 快捷键", MB_OK | MB_ICONINFORMATION);
                break;
            case Command::RowAbove: case Command::RowBelow: case Command::RowDelete:
            case Command::ColLeft: case Command::ColRight: case Command::ColDelete:
                ApplyTableCommand(*state, cmd);
                if (source) {
                    host->FocusWidget(source.get());
                    source->RevealCaret();
                }
                break;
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
    auto findBar = std::make_shared<FindBarWidget>(state);
    auto welcome = std::make_shared<WelcomeWidget>(state);
    auto root = std::make_shared<RootWidget>(state, title, tools, source, preview, splitter,
                                             status, findBar, welcome);

    auto openDemo = [&]() {
        const std::wstring sample = FindSample();
        state->filePath.clear();
        state->fileName = L"Jmark 使用示例.md";
        state->SetText(sample.empty() ? DemoMarkdown() : ReadSample(sample));
        state->showWelcome = false;
        state->OnCommand(Command::ModeSplit);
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
        if (state->OpenFile(path)) {
            PushRecent(recent, state->filePath, state->fileName);
            welcome->SetRecent(toWelcomeRecent(recent));
            state->OnCommand(Command::ModeSplit);
        }
    };

    title->SetWindowButtonHandler([&](int which) {
        if (which < 0) host->Minimize();
        else if (which == 0) host->ToggleMaximize();
        else host->CloseWindow();
    });
    title->SetModeButtonHandler([&](int which) {
        const Command cmd = which == 0
            ? (state->mode == Mode::Preview ? Command::ModeSource : Command::ModePreview)
            : (state->mode == Mode::Split ? Command::ModeSource : Command::ModeSplit);
        run(cmd);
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

    std::function<void()> openFind;
    auto showMenu = [&](int id, wui::Point anchor) {
        std::vector<wui::PopupMenuItem> items;
        switch (id) {
            case 0: // 文件
                items = {menuItem(L"新建", L"Ctrl+N", Command::New),
                         menuItem(L"打开…", L"Ctrl+O", Command::Open),
                         separator(),
                         menuItem(L"保存", L"Ctrl+S", Command::Save),
                         menuItem(L"另存为…", L"Ctrl+Shift+S", Command::SaveAs),
                         separator(),
                         menuItem(L"退出", nullptr, Command::Exit)};
                break;
            case 1: { // 编辑
                wui::PopupMenuItem undoItem;
                undoItem.text = L"撤销"; undoItem.hint = L"Ctrl+Z";
                undoItem.command = command([state]() { state->Undo(); });
                wui::PopupMenuItem redoItem;
                redoItem.text = L"重做"; redoItem.hint = L"Ctrl+Y";
                redoItem.command = command([state]() { state->Redo(); });
                wui::PopupMenuItem findItem;
                findItem.text = L"查找 / 替换 / 标记"; findItem.hint = L"Ctrl+F";
                findItem.command = command(openFind);
                items = {undoItem, redoItem, separator(), findItem, separator(),
                         menuItem(L"在上方插入行", nullptr, Command::RowAbove),
                         menuItem(L"在下方插入行", nullptr, Command::RowBelow),
                         menuItem(L"删除当前行", nullptr, Command::RowDelete),
                         separator(),
                         menuItem(L"在左侧插入列", nullptr, Command::ColLeft),
                         menuItem(L"在右侧插入列", nullptr, Command::ColRight),
                         menuItem(L"删除当前列", nullptr, Command::ColDelete)};
                break;
            }
            case 2: { // 视图
                const std::wstring themeLabel = std::wstring(L"主题: ") +
                    ThemeName(state->theme) + L"  (点击切换)";
                items = {menuItem(L"源码模式", nullptr, Command::ModeSource),
                         menuItem(L"分屏模式", nullptr, Command::ModeSplit),
                         menuItem(L"即时模式", nullptr, Command::ModePreview),
                         separator(),
                         menuItem(themeLabel.c_str(), nullptr, Command::Theme)};
                break;
            }
            case 3: // 帮助
                items = {menuItem(L"快捷键与帮助", nullptr, Command::Help)};
                break;
            case 4: // 表格
                items = {menuItem(L"在上方插入行", nullptr, Command::RowAbove),
                         menuItem(L"在下方插入行", nullptr, Command::RowBelow),
                         menuItem(L"删除当前行", nullptr, Command::RowDelete),
                         separator(),
                         menuItem(L"在左侧插入列", nullptr, Command::ColLeft),
                         menuItem(L"在右侧插入列", nullptr, Command::ColRight),
                         menuItem(L"删除当前列", nullptr, Command::ColDelete)};
                break;
            default: return;
        }
        host->ShowMenu(std::move(items), anchor);
    };
    title->OnMenu = showMenu;
    tools->OnMenu = showMenu;

    auto copySelection = [&](bool cut) {
        const size_t anchor = state->selAnchor == static_cast<size_t>(-1)
                                  ? state->caret : state->selAnchor;
        const size_t a = std::min(anchor, state->caret);
        const size_t b = std::max(anchor, state->caret);
        if (a == b) return;
        if (auto* cb = wui::ClipboardSystem::Get()) {
            cb->SetText(wui::Utf8ToWide(state->buffer.Slice(a, b - a)));
        }
        if (cut) state->EditAt(a, b - a, "");
    };
    auto pasteText = [&]() {
        if (auto* cb = wui::ClipboardSystem::Get()) {
            const std::wstring text = cb->GetText();
            if (!text.empty()) state->EditAt(state->caret, 0, wui::WideToUtf8(text));
        }
    };
    openFind = [&]() {
        state->findOpen = true;
        state->findTab = 0;
        state->findPos = static_cast<size_t>(-1);
        state->findHit = 0;
        host->FocusWidget(findBar.get());
        if (host->Window()) InvalidateRect(host->Window(), nullptr, FALSE);
    };

    JmarkHost::Options options;
    options.title = L"JmarkRimix — 原生 Markdown 编辑器";
    options.theme = [state]() { return state->theme; };
    options.onDropFile = [&](const std::wstring& path) {
        std::wstring ext = std::filesystem::path(path).extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(std::towlower(c));
        });
        if (ext != L".md" && ext != L".markdown" && ext != L".txt") return;
        if (state->OpenFile(path)) state->OnCommand(Command::ModeSplit);
    };
    options.accelerators = {
        {L"Ctrl+N", command([run]() { run(Command::New); })},
        {L"Ctrl+O", command([run]() { run(Command::Open); })},
        {L"Ctrl+S", command([run]() { run(Command::Save); })},
        {L"Ctrl+Shift+S", command([run]() { run(Command::SaveAs); })},
        {L"Ctrl+Z", command([state]() { state->Undo(); })},
        {L"Ctrl+Y", command([state]() { state->Redo(); })},
        {L"Ctrl+Shift+Z", command([state]() { state->Redo(); })},
        {L"Ctrl+C", command([copySelection]() { copySelection(false); })},
        {L"Ctrl+X", command([copySelection]() { copySelection(true); })},
        {L"Ctrl+V", command([pasteText]() { pasteText(); })},
        {L"Ctrl+F", command([openFind]() { openFind(); })},
        {L"F3", command([state]() { state->FindNext(true); })},
        {L"Shift+F3", command([state]() { state->FindNext(false); })},
    };
    bool firstFrame = true;
    unsigned long long savedRevision = state->doc.revision;
    unsigned long long seenRevision = state->doc.revision;
    auto lastEdit = std::chrono::steady_clock::now();
    auto saveDraftNow = [&]() {
        if (state->showWelcome || state->buffer.Size() == 0) return;
        DraftState snapshot;
        snapshot.path = state->filePath;
        snapshot.name = state->fileName;
        snapshot.content = state->buffer.Slice(0, state->buffer.Size());
        snapshot.dirty = state->dirty;
        SaveDraft(snapshot);
        savedRevision = state->doc.revision;
    };
    options.onFrame = [&](float dt) -> bool {
        state->frameMs = static_cast<double>(dt) * 1000.0;
        if (firstFrame) {
            firstFrame = false;
            state->firstFrameMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - started).count();
        }
        if (state->doc.revision != seenRevision) {
            lastEdit = std::chrono::steady_clock::now();
            seenRevision = state->doc.revision;
        }
        if (state->dirty && !state->showWelcome &&
            state->doc.revision != savedRevision &&
            std::chrono::steady_clock::now() - lastEdit > std::chrono::milliseconds(900)) {
            saveDraftNow();
        }
        // First screen: a bounded prefix. The tail is streamed on later frames,
        // so a 100 MB file never blocks the UI thread.
        return state->ParseBudget(2000, 2.0);
    };
    bool closingConfirmed = false;
    options.onClosing = [&]() -> bool {
        if (closingConfirmed) return true;
        if (state->dirty && !state->showWelcome) saveDraftNow();
        SaveSettings({state->theme, state->mode, state->splitRatio});
        SaveRecent(recent);
        if (!state->dirty) return true;
        host->ShowConfirm(L"文档未保存", L"当前文档有未保存的修改。\n\n是否保存后退出？",
                          {L"保存并退出", L"直接退出", L"取消"},
                          [&](int result) {
                              if (result == 2) return;
                              if (result == 0) saveFile(false);
                              closingConfirmed = true;
                              host->CloseWindow();
                          });
        return false;
    };

    const bool pendingRestore = hasDraft && !draft.content.empty() &&
                                !draft.path.empty() && startup.empty();
    state->ParseBudget(2000, 4.0); // first-screen budget before the first paint
    options.onFrame = [base = std::move(options.onFrame), &host, &state, &draft, &recent,
                       &welcome, toWelcomeRecent, pendingRestore, first = true](float dt) mutable {
        const bool keep = base(dt);
        if (first && pendingRestore) {
            first = false;
            const auto onRestoreChoice = [&](int result) {
                if (result == 0) {
                    state->filePath = draft.path;
                    state->fileName = draft.name.empty() ? L"未命名.md" : draft.name;
                    state->SetText(draft.content);
                    state->dirty = draft.dirty;
                    state->showWelcome = false;
                } else {
                    ClearDraft();
                    if (state->OpenFile(draft.path)) {
                        PushRecent(recent, state->filePath, state->fileName);
                        welcome->SetRecent(toWelcomeRecent(recent));
                        state->showWelcome = false;
                        state->OnCommand(Command::ModeSplit);
                    } else {
                        state->showWelcome = true;
                    }
                }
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
