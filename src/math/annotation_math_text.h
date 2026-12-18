#pragma once

#include "core/annot_types.h"
#include "math/math_source.h"

#include <cwchar>
#include <string>

// Text of a math annotation as the renderer expects it. The PDF view and the
// annotated-PDF export must agree, so both use this one definition.
namespace annotation_math_text {

inline std::wstring StripMathDelims(const std::wstring& raw) {
    if (raw.size() >= 4 && raw[0] == L'\\' && raw[1] == L'[' &&
        raw[raw.size() - 2] == L'\\' && raw[raw.size() - 1] == L']') {
        return raw.substr(2, raw.size() - 4);
    }
    if (raw.size() >= 4 && raw[0] == L'\\' && raw[1] == L'(' &&
        raw[raw.size() - 2] == L'\\' && raw[raw.size() - 1] == L')') {
        return raw.substr(2, raw.size() - 4);
    }
    if (raw.size() >= 2 && raw.front() == L'$' && raw.back() == L'$') {
        if (raw.size() >= 4 && raw[1] == L'$' && raw[raw.size() - 2] == L'$') {
            return raw.substr(2, raw.size() - 4);
        }
        return raw.substr(1, raw.size() - 2);
    }
    if (raw.size() >= 9 &&
        (_wcsnicmp(raw.c_str(), L"<math>", 6) == 0) &&
        (_wcsicmp(raw.c_str() + raw.size() - 3, L"</>") == 0)) {
        return raw.substr(6, raw.size() - 9);
    }
    return raw;
}

inline std::wstring StripMarkupTags(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    bool inTag = false;
    for (wchar_t ch : s) {
        if (ch == L'<') {
            inTag = true;
            continue;
        }
        if (ch == L'>' && inTag) {
            inTag = false;
            continue;
        }
        if (!inTag) out.push_back(ch);
    }
    return out;
}

} // namespace annotation_math_text

// Shared with the read-only viewer, which holds the saved text rather than an Annotation.
inline std::wstring NormalizeMathAnnotSource(const std::wstring& text, bool markup) {
    std::wstring body = annotation_math_text::StripMathDelims(text);
    if (markup) {
        body = annotation_math_text::StripMarkupTags(body);
        body = mathrender::NormalizeMarkupSource(body);
    }
    return body;
}

inline std::wstring NormalizeMathAnnotText(const Annotation& ann) {
    return NormalizeMathAnnotSource(ann.text, ann.mathKind == MathKind::Markup);
}
