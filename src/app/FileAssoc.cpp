// SPDX-License-Identifier: MIT
#include "FileAssoc.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <vector>

namespace jrim {
namespace fileassoc {
namespace {

const wchar_t* kExtensions[] = {L".md", L".markdown"};

std::wstring ExePath() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::wstring(buf, n);
}

// HKCU\Software\Classes is the per-user association root and needs no admin.
bool SetRegValue(HKEY parent, const std::wstring& sub, const std::wstring& name,
                 const std::wstring& value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(parent, sub.c_str(), 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const LONG rc = RegSetValueExW(key, name.empty() ? nullptr : name.c_str(), 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

std::wstring GetRegValue(HKEY parent, const std::wstring& sub, const std::wstring& name) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(parent, sub.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t buf[1024]{};
    DWORD bytes = sizeof(buf);
    const LONG rc = RegQueryValueExW(key, name.empty() ? nullptr : name.c_str(),
        nullptr, nullptr, reinterpret_cast<BYTE*>(buf), &bytes);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return {};
    return std::wstring(buf, bytes / sizeof(wchar_t));
}

// Explorer caches the per-extension default in UserChoice with a system-verified
// hash, so it cannot be rewritten directly. Deleting the stale entry makes the
// system fall back to the per-user Classes association written by Associate()
// -- a plain HKCU delete, no admin required.
std::wstring UserChoiceProgId(const std::wstring& ext) {
    return GetRegValue(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\" + ext +
            L"\\UserChoice",
        L"ProgId");
}

void ClearUserChoice(const std::wstring& ext) {
    RegDeleteTreeW(HKEY_CURRENT_USER,
        (L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\" + ext +
         L"\\UserChoice").c_str());
}

bool DefaultIsJmark(const std::wstring& ext) {
    // Explorer prefers FileExts\<ext>\UserChoice over the Classes root, so a
    // stale choice pointing elsewhere keeps Jmark stuck in the "Open with"
    // list instead of being the default.
    const std::wstring choice = UserChoiceProgId(ext);
    if (!choice.empty() && choice != kProgId) return false;
    const std::wstring root = L"Software\\Classes\\";
    const std::wstring prog = GetRegValue(HKEY_CURRENT_USER, root + ext, L"");
    if (prog != kProgId) return false;
    const std::wstring cmd = GetRegValue(HKEY_CURRENT_USER,
        root + kProgId + L"\\shell\\open\\command", L"");
    return cmd.find(L"Jmark.exe") != std::wstring::npos;
}

} // namespace

std::wstring OpenCommand(const std::wstring& exe) {
    return L"\"" + exe + L"\" \"%1\"";
}

bool IsAssociated() {
    for (const wchar_t* ext : kExtensions) {
        if (!DefaultIsJmark(ext)) return false;
    }
    return true;
}

bool Associate() {
    const std::wstring root = L"Software\\Classes\\";
    const std::wstring exe = ExePath();
    const std::wstring cmd = OpenCommand(exe);
    const std::wstring icon = L"\"" + exe + L"\",0";
    const std::wstring progRoot = root + kProgId;
    bool ok = SetRegValue(HKEY_CURRENT_USER, progRoot, L"", L"Jmark Markdown 文档") &&
              SetRegValue(HKEY_CURRENT_USER, progRoot + L"\\DefaultIcon", L"", icon) &&
              SetRegValue(HKEY_CURRENT_USER, progRoot + L"\\shell\\open\\command", L"", cmd);
    for (const wchar_t* ext : kExtensions) {
        ok = SetRegValue(HKEY_CURRENT_USER, root + ext, L"", kProgId) && ok;
        // Offer Jmark in the "Open with" list as well.
        ok = SetRegValue(HKEY_CURRENT_USER,
                         root + ext + L"\\OpenWithProgids", kProgId, L"") && ok;
        // Drop a stale default choice so the Classes association above becomes
        // the default immediately instead of only a list entry.
        ClearUserChoice(ext);
    }
    if (ok) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return ok;
}

bool Unassociate() {
    const std::wstring root = L"Software\\Classes\\";
    // Only remove associations that actually point at our ProgId.
    std::vector<std::wstring> toDelete;
    for (const wchar_t* ext : kExtensions) {
        if (GetRegValue(HKEY_CURRENT_USER, root + ext, L"") == kProgId) {
            toDelete.push_back(root + ext);
        }
    }
    const std::wstring cmd = GetRegValue(HKEY_CURRENT_USER,
        root + kProgId + L"\\shell\\open\\command", L"");
    if (cmd.find(L"Jmark.exe") != std::wstring::npos) {
        toDelete.push_back(root + kProgId);
    }
    bool ok = true;
    for (const auto& key : toDelete) {
        if (RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str()) != ERROR_SUCCESS) ok = false;
    }
    // If Explorer's cached default still names our ProgId, clear it so the
    // system falls back to whatever was the previous default, not a dangling one.
    for (const wchar_t* ext : kExtensions) {
        if (UserChoiceProgId(ext) == kProgId) ClearUserChoice(ext);
    }
    if (ok) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return ok;
}

} // namespace fileassoc
} // namespace jrim
