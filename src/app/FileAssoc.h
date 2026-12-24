// SPDX-License-Identifier: MIT
// Windows file association for .md / .markdown (current user only, no admin).
#pragma once

#include <string>

namespace jrim {
namespace fileassoc {

// ProgId used for Jmark's Markdown file association.
constexpr wchar_t kProgId[] = L"JmarkMarkdown";

// Builds the shell "open" command for `exe` (quoted exe + "%1"). Exposed so
// the headless tests can verify the format without touching the registry.
std::wstring OpenCommand(const std::wstring& exe);

// True when both .md and .markdown default to Jmark's ProgId.
bool IsAssociated();

// Registers .md / .markdown to open with the currently running Jmark.exe.
bool Associate();

// Open the Windows Settings "Set defaults for Jmark" page (requires Associate()
// to have registered the app's Capabilities). Windows 8+ does not let an app
// set itself as the default handler programmatically, so this is the official
// path; the user confirms once in the Settings UI.
bool OpenDefaultAppsUI();

// Removes Jmark's association (only if the ProgId still belongs to us).
bool Unassociate();

} // namespace fileassoc
} // namespace jrim
