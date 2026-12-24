// SPDX-License-Identifier: MIT
#include "FileAssoc.h"

#include <windows.h>
#include <objbase.h>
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

// Windows 8+ forbids apps from setting themselves as the default handler:
// FileExts\<ext>\UserChoice carries a system-verified hash and a Deny ACE, and
// removing it makes the shell drop to "no association" rather than fall back to
// Classes (SetAppAsDefault is not supported since Windows 8 and returns
// ERROR_NO_ASSOCIATION). The official route is the Settings UI: register the
// app's Capabilities and open the "Set defaults for Jmark" page with
// IApplicationAssociationRegistrationUI::LaunchAdvancedAssociationUI, where the
// user confirms once. Everything below writes HKCU only and needs no admin.

std::wstring UserChoiceProgId(const std::wstring& ext) {
    return GetRegValue(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\" + ext +
            L"\\UserChoice",
        L"ProgId");
}

bool DefaultIsJmark(const std::wstring& ext) {
    // Explorer prefers FileExts\<ext>\UserChoice over the Classes root, so a
    // choice pointing elsewhere means Jmark is only in the "Open with" list.
    const std::wstring choice = UserChoiceProgId(ext);
    if (!choice.empty() && choice != kProgId) return false;
    const std::wstring root = L"Software\\Classes\\";
    const std::wstring prog = GetRegValue(HKEY_CURRENT_USER, root + ext, L"");
    if (prog != kProgId) return false;
    const std::wstring cmd = GetRegValue(HKEY_CURRENT_USER,
        root + kProgId + L"\\shell\\open\\command", L"");
    return cmd.find(L"Jmark.exe") != std::wstring::npos;
}

// Makes Jmark visible to the Settings app as an app that can own .md files.
void RegisterCapabilities() {
    SetRegValue(HKEY_CURRENT_USER, L"Software\\Jmark\\Capabilities",
                L"ApplicationName", L"Jmark");
    SetRegValue(HKEY_CURRENT_USER, L"Software\\Jmark\\Capabilities",
                L"ApplicationDescription", L"Jmark Markdown 编辑器");
    SetRegValue(HKEY_CURRENT_USER,
                L"Software\\Jmark\\Capabilities\\FileAssociations", L".md", kProgId);
    SetRegValue(HKEY_CURRENT_USER,
                L"Software\\Jmark\\Capabilities\\FileAssociations", L".markdown", kProgId);
    SetRegValue(HKEY_CURRENT_USER, L"Software\\RegisteredApplications",
                L"Jmark", L"Software\\Jmark\\Capabilities");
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
    }
    RegisterCapabilities(); // lets the Settings app list Jmark for .md / .markdown
    if (ok) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return ok;
}

bool OpenDefaultAppsUI() {
    constexpr GUID kClsidAssocRegistrationUI = {
        0x1968106d, 0xf3b5, 0x44cf, {0x89, 0x0e, 0x11, 0x6f, 0xcb, 0x9e, 0xce, 0xf1}};
    constexpr GUID kIidAssocRegistrationUI = {
        0x1f76a5f9, 0x8dd4, 0x471b, {0xae, 0xb5, 0x6e, 0x0f, 0xf7, 0xb1, 0xba, 0x4e}};
    // Minimal vtable: IApplicationAssociationRegistrationUI adds exactly one
    // method after IUnknown (LaunchAdvancedAssociationUI).
    struct AssocUI : IUnknown {
        virtual HRESULT STDMETHODCALLTYPE LaunchAdvancedAssociationUI(LPCWSTR app) = 0;
    };
    RegisterCapabilities();
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    AssocUI* ui = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(kClsidAssocRegistrationUI, nullptr,
                                   CLSCTX_INPROC_SERVER, kIidAssocRegistrationUI,
                                   reinterpret_cast<void**>(&ui))) &&
        ui != nullptr) {
        ok = SUCCEEDED(ui->LaunchAdvancedAssociationUI(L"Jmark"));
        ui->Release();
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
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
    if (ok) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return ok;
}

} // namespace fileassoc
} // namespace jrim
