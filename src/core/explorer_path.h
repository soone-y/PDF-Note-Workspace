#pragma once

#include <windows.h>

#include <string>

// Full path of the Windows Explorer. ShellExecute looks for a bare
// "explorer.exe" in the current directory first, and opening a document from a
// folder makes that folder current: a program of the same name placed beside
// the document would run instead. When Windows cannot name its folder, the
// result is a path that cannot exist, so the launch fails and is reported.
[[nodiscard]] inline std::wstring WindowsExplorerPath() {
    std::wstring path(GetSystemWindowsDirectoryW(nullptr, 0), L'\0');
    const UINT length = GetSystemWindowsDirectoryW(path.data(), static_cast<UINT>(path.size()));
    if (length == 0 || length >= path.size()) return L"?:\\explorer.exe";
    path.resize(length);
    if (path.back() != L'\\') path.push_back(L'\\');
    return path + L"explorer.exe";
}
