// file: ui/dialogs/rename_name_selection.h
#pragma once

#include <string>

// Selection ranges for the rename prompt's new-name field. A file name opens
// with only its stem selected, so typing keeps the extension; F2 then cycles
// stem -> whole name -> extension. Names without an extension (folders, or a
// file such as ".clro") always select the whole name.
namespace rename_name_selection {

struct Range {
    int start = 0;
    int end = 0;  // Exclusive, in UTF-16 code units as EM_SETSEL expects.
    friend bool operator==(const Range& a, const Range& b) { return a.start == b.start && a.end == b.end; }
};

// Position of the extension's dot, or npos when the name has no extension.
// A leading dot ("."-prefixed names) and a trailing dot are not extensions.
inline std::wstring::size_type ExtensionDot(const std::wstring& name) {
    const auto dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= name.size()) return std::wstring::npos;
    return dot;
}

inline Range Whole(const std::wstring& name) { return {0, static_cast<int>(name.size())}; }

inline Range Initial(const std::wstring& name, bool fileName) {
    const auto dot = fileName ? ExtensionDot(name) : std::wstring::npos;
    if (dot == std::wstring::npos) return Whole(name);
    return {0, static_cast<int>(dot)};
}

// The next range in the F2 cycle, from the current selection. A selection that
// matches none of the three steps starts the cycle again at the stem.
inline Range Next(const std::wstring& name, bool fileName, Range current) {
    const auto dot = fileName ? ExtensionDot(name) : std::wstring::npos;
    if (dot == std::wstring::npos) return Whole(name);
    const Range stem{0, static_cast<int>(dot)};
    const Range whole = Whole(name);
    const Range extension{static_cast<int>(dot) + 1, static_cast<int>(name.size())};
    if (current == stem) return whole;
    if (current == whole) return extension;
    return stem;
}

}  // namespace rename_name_selection
