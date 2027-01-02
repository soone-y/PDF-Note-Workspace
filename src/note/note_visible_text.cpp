#include "note/note_visible_text.h"

#include "note/note_markdown_escape.h"

#include <algorithm>
#include <optional>

namespace note {
namespace {

size_t SourceUnitLength(std::wstring_view raw, size_t pos, bool clro) {
    return std::max<size_t>(1, MarkdownEscapeLength(raw, pos, clro));
}

std::optional<size_t> InlineLinkLabelLength(std::wstring_view raw, bool clro) {
    if (raw.size() < 4 || raw.front() != L'[' || raw.back() != L')') return std::nullopt;
    size_t closeBracket = raw.find(L']');
    while (closeBracket != std::wstring_view::npos && IsMarkdownDelimiterEscaped(raw, closeBracket, clro))
        closeBracket = raw.find(L']', closeBracket + 1);
    if (closeBracket == std::wstring_view::npos || closeBracket + 1 >= raw.size() ||
        raw[closeBracket + 1] != L'(') return std::nullopt;
    return closeBracket - 1;
}

} // namespace

size_t VisibleCharsBeforeRawOffset(std::wstring_view raw, size_t rawOffset,
                                   bool decodeMarkdownEscapes, bool clro) {
    rawOffset = std::min(rawOffset, raw.size());
    if (!decodeMarkdownEscapes) return rawOffset;
    if (const auto labelLength = InlineLinkLabelLength(raw, clro)) {
        raw = raw.substr(1, *labelLength);
        rawOffset = rawOffset <= 1 ? 0 : std::min(rawOffset - 1, *labelLength);
    }

    size_t visible = 0;
    for (size_t pos = 0; pos < rawOffset;) {
        const size_t length = SourceUnitLength(raw, pos, clro);
        if (length > rawOffset - pos) break;
        pos += length;
        ++visible;
    }
    return visible;
}

size_t RawOffsetForVisibleCharCount(std::wstring_view raw, size_t visibleCount,
                                    bool decodeMarkdownEscapes, bool clro) {
    if (visibleCount == 0) return 0;
    if (!decodeMarkdownEscapes) return std::min(visibleCount, raw.size());
    const auto labelLength = InlineLinkLabelLength(raw, clro);
    if (labelLength) raw = raw.substr(1, *labelLength);

    size_t pos = 0;
    while (pos < raw.size() && visibleCount > 0) {
        pos += SourceUnitLength(raw, pos, clro);
        --visibleCount;
    }
    return pos + (labelLength ? 1 : 0);
}

} // namespace note
