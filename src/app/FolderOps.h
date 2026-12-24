// SPDX-License-Identifier: MIT
// Pure path helpers shared by the sidebar's folder rename/delete actions and
// the headless tests. No Win32 or filesystem I/O here.
#pragma once

#include <cwctype>
#include <string>

namespace jrim::folderops {

inline std::wstring TrimSlashes(std::wstring s) {
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return s;
}

inline bool IsValidEntryName(const std::wstring& name) {
    if (name.empty() || name == L"." || name == L"..") return false;
    if (name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) return false;
    for (wchar_t c : name) {
        if (c < 32) return false;
    }
    return true;
}

// Windows paths are case-insensitive; compare after folding case and dropping
// any trailing separator so "D:\A" and "D:\A\" are the same directory.
inline bool EqualsPath(const std::wstring& a, const std::wstring& b) {
    const std::wstring x = TrimSlashes(a);
    const std::wstring y = TrimSlashes(b);
    if (x.size() != y.size()) return false;
    for (size_t i = 0; i < x.size(); ++i) {
        if (std::towlower(x[i]) != std::towlower(y[i])) return false;
    }
    return true;
}

inline bool IsPathWithin(const std::wstring& path, const std::wstring& dir) {
    const std::wstring p = TrimSlashes(path);
    const std::wstring d = TrimSlashes(dir);
    if (d.empty() || p.size() <= d.size()) return false;
    for (size_t i = 0; i < d.size(); ++i) {
        if (std::towlower(p[i]) != std::towlower(d[i])) return false;
    }
    return p[d.size()] == L'\\' || p[d.size()] == L'/';
}

inline bool IsPathAtOrWithin(const std::wstring& path, const std::wstring& dir) {
    return EqualsPath(path, dir) || IsPathWithin(path, dir);
}

// Rewrite `path` when it sits at or under `fromDir`, replacing that prefix with
// `toDir`. Paths outside the subtree are returned unchanged.
inline std::wstring RebaseWithin(const std::wstring& path, const std::wstring& fromDir,
                                 const std::wstring& toDir) {
    const std::wstring p = TrimSlashes(path);
    const std::wstring from = TrimSlashes(fromDir);
    const std::wstring to = TrimSlashes(toDir);
    if (EqualsPath(p, from)) return to;
    if (!IsPathWithin(p, from)) return path;
    return to + p.substr(from.size());
}

} // namespace jrim::folderops
