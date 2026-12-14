// file: core/explorer_path_text.h
#pragma once

// Text form of a path for the clipboard: what File Explorer's address bar, a
// file dialog or a command prompt accepts when pasted.  The application keeps
// long paths in the extended form (\\?\C:\... or \\?\UNC\server\...), which
// Explorer does not accept, so that prefix is removed; separators become
// backslashes.  Display and clipboard text only: never use the result for a
// file operation (it may exceed the classic path length).

#include <string>
#include <string_view>

namespace explorer_path_text {

[[nodiscard]] inline std::wstring ForPaste(std::wstring path) {
    constexpr std::wstring_view kUnc = L"\\\\?\\UNC\\";
    constexpr std::wstring_view kLocal = L"\\\\?\\";
    for (auto& ch : path) {
        if (ch == L'/') ch = L'\\';
    }
    if (path.compare(0, kUnc.size(), kUnc) == 0) {
        path = L"\\\\" + path.substr(kUnc.size());
    } else if (path.compare(0, kLocal.size(), kLocal) == 0) {
        path.erase(0, kLocal.size());
    }
    while (!path.empty() && (path.back() == L'\r' || path.back() == L'\n' ||
                             path.back() == L' ' || path.back() == L'\t')) {
        path.pop_back();
    }
    return path;
}

} // namespace explorer_path_text
