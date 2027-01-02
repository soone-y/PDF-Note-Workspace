#pragma once

#include <string>
#include <string_view>

namespace note {

// Markdown defines a backslash escape only for ASCII punctuation (and line
// breaks). U+00A5 YEN SIGN is deliberately not included: it is ordinary text.
inline bool IsMarkdownEscapableCharacter(wchar_t ch) {
    switch (ch) {
    case L'!': case L'\"': case L'#': case L'$': case L'%': case L'&': case L'\'':
    case L'(': case L')': case L'*': case L'+': case L',': case L'-': case L'.':
    case L'/': case L':': case L';': case L'<': case L'=': case L'>': case L'?':
    case L'@': case L'[': case L'\\': case L']': case L'^': case L'_': case L'`':
    case L'{': case L'|': case L'}': case L'~': case L'\n': case L'\r':
        return true;
    default:
        return false;
    }
}

inline bool IsMarkdownBackslashEscapeAt(std::wstring_view text, size_t pos) {
    return pos + 1 < text.size() && text[pos] == L'\\' &&
           IsMarkdownEscapableCharacter(text[pos + 1]);
}

// Consume exactly one displayed UTF-16 unit. A trailing !/ stays visible,
// including at a line ending. A following surrogate continues normally.
[[nodiscard]] inline size_t MarkdownEscapeLength(std::wstring_view text, size_t pos, bool clro) noexcept {
    if (pos >= text.size()) return 0;
    if (clro && text.size() - pos >= 3 && text[pos] == L'!' && text[pos + 1] == L'/' &&
        text[pos + 2] != L'\r' && text[pos + 2] != L'\n') return 3;
    return IsMarkdownBackslashEscapeAt(text, pos) ? 2 : 0;
}

// Walk only the adjacent prefixes, including overlapping !/! and escaped !.
[[nodiscard]] inline bool IsMarkdownDelimiterEscaped(std::wstring_view text, size_t position,
                                                      bool clro = false) noexcept {
    if (position > text.size()) return false;
    size_t first = position;
    while (first > 0) {
        if (text[first - 1] == L'\\') --first;
        else if (clro && first >= 2 && text[first - 2] == L'!' && text[first - 1] == L'/') first -= 2;
        else break;
    }
    if (!clro) return (position - first) % 2 != 0;
    while (first < position) {
        const size_t length = MarkdownEscapeLength(text, first, clro);
        first += length ? length : 1;
    }
    return first > position;
}

inline std::wstring DecodeMarkdownEscapes(std::wstring_view text, bool clro) {
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (const size_t length = MarkdownEscapeLength(text, i, clro)) i += length - 1;
        out.push_back(text[i]);
    }
    return out;
}

// Finds a rendered MD4C text callback within raw Markdown while retaining the
// complete source span. This keeps escaped pairs (for example `\\*` and
// `\\\\`) together for selections, links, annotations, and exports.
inline bool MatchMarkdownEscapedTextAt(std::wstring_view raw,
                                       size_t start,
                                       std::wstring_view rendered,
                                       size_t* outEnd) {
    if (!outEnd || start > raw.size()) return false;
    size_t source = start;
    for (wchar_t expected : rendered) {
        if (source >= raw.size()) return false;
        if (IsMarkdownBackslashEscapeAt(raw, source)) {
            if (raw[source + 1] != expected) return false;
            source += 2;
            continue;
        }
        if (raw[source] != expected) return false;
        ++source;
    }
    *outEnd = source;
    return true;
}

} // namespace note
