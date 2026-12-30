// SPDX-License-Identifier: MIT
// Native counterpart of the old Jmark localStorage store. State lives under
// %USERPROFILE%\.jmark in three small JSON files: settings / recent / draft.
#pragma once

#include <iosfwd>
#include <string>
#include <utility>
#include <vector>

#include "AppState.h"
#include "Theme.h"

namespace jrim {

std::wstring JmarkDir();

// Minimal JSON value, enough for the flat objects and one array written here.
struct JsonValue {
    enum class Kind { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<JsonValue> array;
    std::vector<std::pair<std::string, JsonValue>> object;

    const JsonValue* Find(const std::string& key) const;
    std::string StringOr(const std::string& key, const std::string& fallback = "") const;
    double NumberOr(const std::string& key, double fallback = 0.0) const;
    bool BoolOr(const std::string& key, bool fallback = false) const;
};

JsonValue ParseJson(const std::string& text);
std::string QuoteJson(const std::string& value);

struct PersistSettings {
    Theme theme = kDefaultTheme;
    Mode mode = Mode::Split;
    float splitRatio = 0.52f;
    // Global text zoom (Ctrl + wheel); shared by source and preview surfaces.
    float fontScale = 1.0f;
    size_t activeTab = 0;
    bool sidebarOpen = false;
    int sidebarPage = 0; // 0 = files, 1 = outline
    // Directory panel root chosen via 文件 → 打开文件夹; empty = follow the active document.
    std::wstring sidebarRoot;
    bool menuExpanded = true;
    // 0 = collapsed, 1 = characters + frame timings, 2 = characters only.
    int statusMetricsLevel = 2;
    // Last window frame, in physical pixels. winW/winH == 0 means "not saved".
    int winX = 0, winY = 0, winW = 0, winH = 0;
    bool maximized = false;
    std::vector<std::wstring> tabPaths;
    // View mode of each restored file, aligned with tabPaths. Saved separately
    // from the session-wide `mode` so every file reopens in the view the user
    // left it in (source / split / instant). Older settings files omit it and
    // fall back to `mode`.
    std::vector<Mode> tabModes;
};

struct RecentEntry {
    std::wstring path;
    std::wstring name;
    long long at = 0;
};

struct DraftState {
    std::wstring path;
    std::wstring name;
    std::string content;
    bool dirty = false;
    long long mtime = 0;
    long long at = 0;
};

// Pure JSON conversion, split out of the file I/O so the format (including
// the per-tab modes) can be round-tripped in headless tests.
PersistSettings DeserializeSettings(const std::string& text);
std::string SerializeSettings(const PersistSettings& settings);

PersistSettings LoadSettings();
void SaveSettings(const PersistSettings& settings);

std::vector<RecentEntry> LoadRecent();
void SaveRecent(const std::vector<RecentEntry>& recent);
void PushRecent(std::vector<RecentEntry>& recent, const std::wstring& path,
                const std::wstring& name, size_t limit = 12);

bool LoadDraft(DraftState& draft);
void SaveDraft(const DraftState& draft);
// Streaming draft writer: serialises the shared buffer chunks straight into
// draft.json without materialising the whole document or a quoted JSON copy.
void SaveDraftSnapshot(const std::wstring& path, const std::wstring& name,
                       const BufferSnapshot& content, bool dirty, long long mtime);
// Pure streaming JSON writer behind SaveDraftSnapshot, split out so tests can
// verify the escaped output without touching the user's draft file.
void WriteDraftJson(std::ostream& out, const std::wstring& path,
                    const std::wstring& name, const BufferSnapshot& content,
                    bool dirty, long long mtime, long long at);
void ClearDraft();

} // namespace jrim
